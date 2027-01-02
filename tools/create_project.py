#!/usr/bin/env python3
from __future__ import annotations

"""
create_project.py — Scaffold a new Phyxel game project.

Creates a standalone game directory with:
  - CMakeLists.txt linking against phyxel_core
  - A GameCallbacks implementation (MyGame.h / MyGame.cpp)
  - main.cpp entry point
  - engine.json default config

When given a --game-definition, generates C++ that loads the full game
(world from pre-baked SQLite, NPCs/dialogue/story from game.json at runtime).

Usage:
  python tools/create_project.py MyAwesomeGame
  python tools/create_project.py MyAwesomeGame --game-definition samples/game_definitions/mountains_rpg.json
  python tools/create_project.py MyAwesomeGame --output ~/projects/MyAwesomeGame
"""

import argparse
import json
import os
import re
import sys
import textwrap
from pathlib import Path


# Test seam for the optional CLI integration. Keeping discovery injectable also
# prevents a broken executable found on PATH from making project generation
# itself untestable.
def shutil_which_for_link(name: str):
    import shutil
    return shutil.which(name)


def create_project(
    name: str,
    output_dir: Path,
    phyxel_root: Path,
    game_definition: dict | None = None,
    link: bool = True,
) -> None:
    """Generate all project files. link=False skips `phyxel link` (a build-only staging copy)."""
    output_dir.mkdir(parents=True, exist_ok=True)

    class_name = name.replace("-", "").replace("_", "")
    name_lower = name.lower().replace(" ", "_")
    header_guard = name.upper().replace("-", "_").replace(" ", "_") + "_H"

    # Compute path to Phyxel root (relative if same drive, absolute otherwise)
    is_relative_path = True
    try:
        phyxel_path = os.path.relpath(phyxel_root, output_dir).replace(os.sep, '/')
    except ValueError:
        # Different drives on Windows — use absolute path
        phyxel_path = str(phyxel_root).replace(os.sep, '/')
        is_relative_path = False

    # Determine if this game has NPCs/dialogue/story from its definition
    has_npcs = False
    has_story = False
    has_player = False
    camera_cfg = None

    if game_definition:
        has_npcs = bool(game_definition.get("npcs"))
        has_story = bool(game_definition.get("story"))
        has_player = bool(game_definition.get("player"))
        camera_cfg = game_definition.get("camera")

    files = {}

    # ── CMakeLists.txt ──────────────────────────────────────────────────
    files["CMakeLists.txt"] = textwrap.dedent(f"""\
        cmake_minimum_required(VERSION 3.15)
        project({name} LANGUAGES CXX)
        set(CMAKE_CXX_STANDARD 17)
        set(CMAKE_CXX_STANDARD_REQUIRED ON)

        # ── Find Phyxel engine ──────────────────────────────────
        set(PHYXEL_ROOT "{f'${{CMAKE_CURRENT_SOURCE_DIR}}/{phyxel_path}' if is_relative_path else phyxel_path}"
            CACHE PATH "Path to Phyxel repository root")
        # Debug info in Release too (no codegen change: /Zi only emits symbols; the
        # exe links /DEBUG so a .pdb ships beside it). Core::CrashHandler symbolizes
        # crash stacks from it — without it a crash is "module unknown, offset 0".
        if(MSVC)
            set(CMAKE_CXX_FLAGS_RELEASE "${{CMAKE_CXX_FLAGS_RELEASE}} /Zi")
            set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${{CMAKE_EXE_LINKER_FLAGS_RELEASE}} /DEBUG /OPT:REF /OPT:ICF")
        endif()
        add_subdirectory(${{PHYXEL_ROOT}} phyxel_build EXCLUDE_FROM_ALL)

        # ── Game executable ─────────────────────────────────────
        add_executable(${{PROJECT_NAME}}
            main.cpp
            {class_name}.cpp
            {class_name}.h
        )

        target_link_libraries(${{PROJECT_NAME}} PRIVATE phyxel_core)

        # The generated shell is intentionally feature-complete and template
        # heavy. MSVC /O2 can spend tens of minutes optimizing this single TU;
        # /O1 keeps a real optimized Release while making agent iteration sane.
        if(MSVC)
            target_compile_options(${{PROJECT_NAME}} PRIVATE $<$<CONFIG:Release>:/O1>)
        endif()
        target_include_directories(${{PROJECT_NAME}} PRIVATE ${{CMAKE_CURRENT_SOURCE_DIR}})

        if(MSVC)
            set_property(TARGET ${{PROJECT_NAME}} PROPERTY
                MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
            set_target_properties(${{PROJECT_NAME}} PROPERTIES
                LINK_FLAGS "/NODEFAULTLIB:python313t.lib")
        endif()

        # ── Copy runtime assets to build output ─────────────────
        # Seed the engine's default shaders + resources FIRST, then layer the
        # project's own dirs on top so project files win. Without the engine
        # defaults a freshly scaffolded game ships an EMPTY shaders/ (no *.spv →
        # the app exits right after "Framebuffers created successfully") and a
        # resources/ missing humanoid.anim / default_hud.json / fonts / textures /
        # materials.json — i.e. instant crash or an empty, checkerboard world.
        # (game-dev feedback round 5 — UIShowcase.)
        add_custom_command(TARGET ${{PROJECT_NAME}} POST_BUILD
            COMMENT "Copying runtime assets to output directory"
            COMMAND ${{CMAKE_COMMAND}} -E copy_directory
                "${{PHYXEL_ROOT}}/shaders" "$<TARGET_FILE_DIR:${{PROJECT_NAME}}>/shaders"
            COMMAND ${{CMAKE_COMMAND}} -E copy_directory
                "${{PHYXEL_ROOT}}/resources" "$<TARGET_FILE_DIR:${{PROJECT_NAME}}>/resources"
            COMMAND ${{CMAKE_COMMAND}} -E copy_directory
                "${{CMAKE_CURRENT_SOURCE_DIR}}/shaders" "$<TARGET_FILE_DIR:${{PROJECT_NAME}}>/shaders"
            COMMAND ${{CMAKE_COMMAND}} -E copy_directory
                "${{CMAKE_CURRENT_SOURCE_DIR}}/resources" "$<TARGET_FILE_DIR:${{PROJECT_NAME}}>/resources"
            COMMAND ${{CMAKE_COMMAND}} -E copy_directory
                "${{CMAKE_CURRENT_SOURCE_DIR}}/worlds" "$<TARGET_FILE_DIR:${{PROJECT_NAME}}>/worlds"
            COMMAND ${{CMAKE_COMMAND}} -E copy_if_different
                "${{CMAKE_CURRENT_SOURCE_DIR}}/engine.json" "$<TARGET_FILE_DIR:${{PROJECT_NAME}}>/engine.json"
            COMMAND ${{CMAKE_COMMAND}} -E copy_if_different
                "${{CMAKE_CURRENT_SOURCE_DIR}}/game.json" "$<TARGET_FILE_DIR:${{PROJECT_NAME}}>/game.json"
        )
    """)

    # ── Header ──────────────────────────────────────────────────────────
    # Determine what includes and members the game needs
    extra_includes = []
    extra_members = []
    extra_fwd_decls = []

    extra_includes.append('#include "graphics/SceneLights.h"')
    extra_includes.append('#include "graphics/RenderCoordinator.h"')
    extra_includes.append('#include "scene/AnimatedVoxelCharacter.h"')
    extra_includes.append('#include "ui/GameScreen.h"')
    extra_includes.append('#include "core/TriggerSystem.h"')
    extra_includes.append('#include "core/SoundRegistry.h"')
    extra_includes.append('#include "core/HostActions.h"')
    extra_includes.append('#include "ui/LootContainerHud.h"')
    extra_includes.append('#include "ui/InventoryHud.h"')
    extra_includes.append('#include "ui/EquipmentHud.h"')
    extra_includes.append('#include "core/EquipmentScreen.h"')
    extra_includes.append('#include "core/EquipmentSystem.h"')
    extra_includes.append('#include "core/WorldHealth.h"')
    extra_includes.append('#include <filesystem>')
    extra_includes.append('#include <fstream>')
    extra_includes.append('#include "core/LocationRegistry.h"')
    extra_members.append("    std::unique_ptr<Phyxel::Graphics::RenderCoordinator> renderCoordinator_;")
    extra_members.append("    Phyxel::Scene::AnimatedVoxelCharacter* playerCharacter_ = nullptr;")
    extra_members.append("    std::vector<std::unique_ptr<Phyxel::Scene::Entity>> entities_;")
    extra_members.append("    Phyxel::UI::GameScreen screen_;")
    extra_members.append("    Phyxel::Core::TriggerSystem triggers_;  // declarative when/then win conditions (game.json \"triggers\")")
    extra_members.append("    nlohmann::json lastWorldHealth_;  // WorldHealth::check on every world scene ready (layer B self-check)")
    extra_members.append("    std::string lastLintSignature_;    // visible-screen set the HUD layout lint last ran on")
    extra_members.append("    int lintArmFrames_ = 0;             // frames until the deferred HUD lint runs")
    extra_members.append("    glm::uvec2 lastUiWindow_{0u, 0u};    // last window size the HUD was placed for (G-132)")
    extra_members.append("    Phyxel::Core::Currency wallet_;         // the player's money (never an inventory item)")
    extra_members.append("    Phyxel::Core::ClickToMove clickToMove_;  // click the ground -> walk the NavGraph route (G-75)")
    extra_members.append("    std::thread animWarmThread_;             // parses the game's .anim rigs into AnimationSystem's cache during the intro (G-181)")
    extra_members.append("    bool walkLmbHeld_ = false;              // edge guard for out-of-combat clicks")
    extra_members.append("    bool pointerMode_ = false;              // turn-based ruleset: free cursor, LMB is a pointer click")
    extra_members.append("    Phyxel::Core::ClickToMove::Result lastWalkResult_ = Phyxel::Core::ClickToMove::Result::Idle;")
    extra_members.append("    nlohmann::json pointerClick(Phyxel::Core::EngineRuntime& engine, const glm::vec2& click, bool rightButton);")
    extra_members.append("    nlohmann::json apiPointerClick(float x, float y, const std::string& button) override { return engine_ ? pointerClick(*engine_, {x, y}, button == \"right\") : nlohmann::json{{\"error\", \"no engine\"}}; }")
    extra_members.append("    bool clickToMoveEnabled_ = false;       // game.json controls.clickToMove (WoW default: off)")
    extra_members.append("    bool pointerLmbHeld_ = false, pointerRmbHeld_ = false;   // click-vs-drag tracking")
    extra_members.append("    glm::vec2 pointerLmbPress_{0.0f}, pointerRmbPress_{0.0f};")
    extra_members.append("    bool pointerDragging_ = false;          // a held button moved past the click threshold")
    extra_members.append("    bool interactKeyDown_ = false;          // edge guard for the Interact action")
    extra_members.append("    bool interactionCycleKeyDown_ = false; // Tab/Shift+Tab selected-interactable cycle")
    extra_members.append("    bool interactionClearKeyDown_ = false; // Backspace clears an explicit interaction lock")
    extra_members.append("    bool characterKeyDown_ = false;         // edge guard for the ToggleCharacter action (G-133)")
    extra_members.append("    bool panelCursorDirty_ = false;         // an authored HUD panel opened/closed: recheck the cursor")
    extra_members.append("    bool progressionAutoLevel_ = true;      // game.json progression.auto_level")
    extra_members.append("    void emitProgressionEvents(const Phyxel::Core::PlayerProgression::Events& ev);")
    extra_members.append("    void onProgressionEvents(const std::vector<std::pair<std::string, nlohmann::json>>& ev) override { emitProgressionEvents(ev); }")
    extra_members.append("    bool inventoryKeyDown_ = false;         // edge guard for the ToggleInventory action")
    extra_members.append("    std::optional<std::string> characterSheetToken(const std::string& key) const;  // {{sheet.*}} for character_screen.json")
    extra_members.append("    std::unique_ptr<Phyxel::RaycastVisualizer> raycastVisualizer_;   // world-space line pass (target rings)")
    extra_includes.append('#include "core/GameDefinitionLoader.h"')
    extra_members.append("    Phyxel::Core::GameSubsystems gameSubsystems_;  // persistent: the SceneManager keeps a pointer to it")
    # Editor-parity gameplay state (docs/game-production/StandaloneParityGaps.md §1):
    # objectives + persistence exist in the SHIPPED game, not just the editor host.
    extra_includes.append('#include "core/ObjectiveTracker.h"')
    extra_includes.append('#include "core/PlayerProfile.h"')
    extra_includes.append('#include "core/SaveSlots.h"')
    extra_includes.append('#include "core/AssetManager.h"')
    extra_includes.append('#include <ctime>')
    extra_includes.append('#include "core/ActionBar.h"')
    # Turn-based combat in the SHIPPED game (StandaloneParityGaps.md §1, CombatDirector
    # row): the same director/AI/player-turn stack the editor wires (Application.cpp
    # ~554-589 + 1847-1859), minus editor-only cast visuals. game.json "combat.mode"
    # selects the ruleset; a "start_combat" trigger action begins authored encounters.
    extra_includes.append('#include "core/CombatDirector.h"')
    extra_includes.append('#include "core/CombatAISystem.h"')
    extra_includes.append('#include "core/PlayerTurnController.h"')
    extra_includes.append('#include "core/RealTimePlayerCombat.h"')
    extra_includes.append('#include "core/CombatSystem.h"')
    extra_includes.append('#include "core/WeaponRequirements.h"')
    extra_includes.append('#include "core/RangedWeaponSystem.h"')
    extra_includes.append('#include "core/RangedWeaponHost.h"')
    extra_includes.append('#include "core/VfxSystem.h"')
    # Spellcasting (shipped-game parity with the editor's cast path)
    extra_includes.append('#include "core/VfxDirector.h"')
    extra_includes.append('#include "core/SpellVfxMapper.h"')
    extra_includes.append('#include "core/SpellDefinition.h"')
    extra_includes.append('#include "core/SpellAnimMapper.h"')
    extra_includes.append('#include "core/Party.h"')
    extra_includes.append('#include "core/PartyCommandController.h"')
    extra_includes.append('#include "core/CinematicTimeline.h"')
    extra_includes.append('#include "core/PathMotion.h"')
    extra_includes.append('#include "core/NpcMoveOrders.h"')
    extra_includes.append('#include "core/Subtitles.h"')
    extra_includes.append('#include "core/PlayerFeedback.h"')
    extra_includes.append('#include "ui/SubtitleHud.h"')
    extra_includes.append('#include "core/VideoPlayback.h"')
    extra_includes.append('#include "ui/VideoHud.h"')
    extra_includes.append('#include "ui/CharacterPreview.h"')
    extra_includes.append('#include "scene/CharacterRigPath.h"')
    extra_includes.append('#include "ui/CharacterPreviewSource.h"')
    extra_includes.append('#include "core/Props.h"')
    extra_includes.append('#include "core/CinematicCameraSolver.h"')
    extra_includes.append('#include "core/SemanticAnimationResolver.h"')
    extra_includes.append('#include "core/DiceSystem.h"')
    extra_includes.append('#include "scene/CharacterTurnBody.h"')
    extra_includes.append('#include "scene/NPCEntity.h"')
    extra_members.append("    Phyxel::Core::CombatDirector combatDirector_;        // initiative + turn order (single source of combat truth)")
    extra_members.append("    Phyxel::Core::CombatAISystem combatAI_;              // runs enemy turns through TurnActor")
    extra_members.append("    Phyxel::Core::PlayerTurnController playerTurn_;      // player intents -> the same TurnActor path")
    extra_members.append("    Phyxel::Core::RealTimePlayerCombat realTimePlayerCombat_;  // KOTOR-style target/action queue + tactical pause")
    extra_members.append("    Phyxel::Core::Party rpgParty_;")
    extra_members.append("    Phyxel::Core::PartyCommandController partyCommands_;  // KES-F01 selection + per-member typed queues")
    extra_members.append("    Phyxel::Core::CinematicTimeline cinematicTimeline_;  // KES-F02 data-driven waits + cancellable ownership")
    extra_members.append("    Phyxel::Core::PathMotion pathMotion_;  // move_along_path: timed camera / prop / actor routes (shared with the editor)")
    extra_members.append("    Phyxel::Core::NpcMoveOrders npcMoves_;  // walk_npc_to: finite NPC move orders (shared with the editor)")
    extra_members.append("    Phyxel::Core::PlayerFeedback playerFeedback_;  // camera_shake / attach_effect (shared with the editor)")
    extra_members.append("    bool resolveActorPosition_(const std::string& id, glm::vec3& out) const {")
    extra_members.append("        if (id == \"player\") { if (!playerCharacter_) return false; out = playerCharacter_->getPosition(); return true; }")
    extra_members.append("        if (entityRegistry_) if (auto* e = entityRegistry_->getEntity(id)) { out = e->getPosition(); return true; }")
    extra_members.append("        return false;")
    extra_members.append("    }")
    extra_members.append("    Phyxel::Core::SubtitleQueue subtitles_;  // show_subtitle: timed non-interactive captions (shared with the editor)")
    extra_members.append("    nlohmann::json settingDefaults_ = nlohmann::json::object();  // game.json settingDefaults: the game's own options' defaults")
    extra_members.append("    Phyxel::Core::VideoPlayback video_;  // play_video: full-screen pre-rendered movies (shared with the editor)")
    extra_members.append("    int videoStream_ = -1, videoStreamRate_ = 0;  // its soundtrack's AudioSystem stream")
    extra_members.append("    Phyxel::Core::SemanticAnimationResolver semanticAnimations_;  // rig-independent authored pose names")
    extra_members.append("    std::unordered_map<std::string, Phyxel::Core::SemanticAnimationResolver::PoseHandle> semanticPoseHandles_;")
    extra_members.append("    std::unordered_map<std::string, bool> semanticPosePreviousSuspension_;")
    extra_members.append("    nlohmann::json cinematicDefinitions_ = nlohmann::json::object();")
    extra_members.append("    nlohmann::json lastCameraValidation_ = nullptr;  // KES-F03 live authored-camera diagnostics")
    extra_members.append("    std::unordered_map<std::string, std::unique_ptr<Phyxel::Core::RealTimePlayerCombat>> partyCombatants_;  // direct companion command executors")
    extra_members.append("    std::unordered_set<uint64_t> partyDispatched_;  // command sequence already handed to authoritative combat")
    extra_members.append("    std::unordered_map<uint64_t, int> partyRangedStage_;  // semantic draw/aim/release stage for player shots")
    extra_members.append("    std::unordered_map<uint64_t, float> partyRangedTimer_; // frame-local staged ranged timing")
    extra_members.append("    std::unordered_map<std::string, float> partyRangedReadyAt_; // authored per-weapon cooldown on ordinary queued fire")
    extra_members.append("    bool partyPlayerInitialized_ = false;  // select the player once after scene spawn")
    extra_members.append("    std::unique_ptr<Phyxel::Core::CombatSystem> combatSystem_;  // the applyDamage funnel")
    extra_members.append("    std::unique_ptr<Phyxel::Core::RangedWeaponSystem> rangedWeapons_;  // authoritative travelling weapon shots")
    extra_members.append("    std::unordered_map<Phyxel::Scene::AnimatedVoxelCharacter*, std::unique_ptr<Phyxel::Scene::CharacterTurnBody>> turnBodies_;")
    # Progression: kill/quest XP -> CharacterProgression::awardXP -> level-up.
    # Authored via game.json "progression" {class, race, kill_xp, objective_xp}.
    extra_includes.append('#include "core/CharacterSheet.h"')
    extra_includes.append('#include "core/CharacterProgression.h"')
    extra_includes.append('#include "core/ClassDefinition.h"')
    extra_includes.append('#include "core/RaceDefinition.h"')
    extra_includes.append('#include "core/ProficiencySystem.h"')
    extra_members.append("    Phyxel::Core::CharacterSheet playerSheet_;  // progression: XP/level/classes")
    extra_members.append("    int killXp_ = 0;       // XP per enemy killed (game.json progression.kill_xp)")
    extra_members.append("    int objectiveXp_ = 0;  // XP per objective completed (progression.objective_xp)")
    extra_members.append("    bool profileRestored_ = false;  // profile restore runs ONCE per session, at the first world-scene load (a menu-start game has no world DB open at boot)")
    # Inventory: loot via the give_item trigger action; persists in the profile blob.
    extra_includes.append('#include "core/Inventory.h"')
    extra_includes.append('#include "ui/MinimapHud.h"')
    extra_includes.append('#include "ui/PartyQueueHud.h"')
    extra_includes.append('#include "ui/DisplayModesHud.h"')
    extra_includes.append('#include "ui/KeybindingHud.h"')
    extra_includes.append('#include "ui/StoryHud.h"')
    extra_includes.append('#include "core/ItemRegistry.h"')
    extra_includes.append('#include "core/LootContainerManager.h"')
    extra_includes.append('#include "core/interactions/LootContainerInteractionHandler.h"')
    extra_includes.append('#include "core/WorldFixtures.h"')
    extra_includes.append('#include "core/AmbientEmitters.h"')
    extra_includes.append('#include "core/AmbientVfx.h"')
    extra_includes.append('#include "core/Localization.h"')
    extra_includes.append('#include "core/interactions/FixtureInteractionHandler.h"')
    extra_members.append("    Phyxel::Core::Inventory inventory_;  // player inventory (loot; persisted via PlayerProfile)")
    extra_members.append("    Phyxel::Core::LootContainerManager lootContainers_;  // authored persistent world containers")
    extra_members.append("    Phyxel::Core::WorldFixtures worldFixtures_;  // game.json fixtures (shared with the editor)")
    extra_members.append("    bool lootTakeAllKeyDown_ = false;  // Space in an open container")
    extra_members.append("    bool lootEquipKeyDown_ = false;    // R equips the first carried weapon")
    extra_members.append("    bool endTurnKeyDown_ = false;  // Space = End Turn edge detector (turn-based combat)")
    extra_members.append("    bool combatAttackKeyDown_ = false;  // F queues one selected/nearest real-time attack")
    extra_members.append("    bool combatPauseKeyDown_ = false;   // Space toggles tactical pause in real-time combat")
    extra_members.append("    bool partyCycleKeyDown_ = false;   // K selects the next controllable party member")
    extra_members.append("    bool partyCancelKeyDown_ = false;  // X cancels the selected member's last queued action")
    extra_members.append("    bool partyReorderKeyDown_ = false; // V promotes the selected member's last queued action")
    extra_members.append("    bool partyAbilityKeyDown_ = false; // Z queues a weapon ability")
    extra_members.append("    bool partyItemKeyDown_ = false;    // H queues a health item")
    extra_members.append("    bool partyPolicyKeyDown_ = false;  // O cycles manual/assist/defensive/hold")
    extra_members.append("    std::string playerWeaponId_;       // game.json player.weapon, rendered through CharacterHeldItem")
    extra_members.append("    std::string initialPlayerWeaponId_; // reset value for New Game")
    extra_members.append("    bool equipPlayerItem(const std::string& itemId);  // inventory -> visible main hand")
    extra_members.append("    bool dlgKeyDown_[6] = {};      // edge detectors for E, Enter, 1-4 (dialogue keys)")
    extra_members.append("    bool barKeyDown_[13] = {};     // G-150: edge detectors for the 12 bar keys + the spellbook toggle")
    extra_members.append("    bool spellbookOpen_ = false;   // G-150: the abilities panel you drag from")
    extra_members.append("    bool autoPauseSpellbookWasOpen_ = false;   // edge detection: action_menu auto-pause")
    extra_members.append("    std::string autoPauseLastTarget_;          // edge detection: target_selected auto-pause")
    extra_members.append("    bool victoryEmitted_ = false;  // combat_victory fired once per encounter (kill path OR escape path)")
    extra_members.append("    bool loseAutoGameOver_ = true; // player death -> game-over screen (game.json lose.auto_game_over)")
    extra_members.append("    bool deathRespawn_ = false;    // game.json player.deathPolicy \"respawn\": revive after respawnDelay_")
    extra_members.append("    float respawnDelay_ = 3.0f;    // game.json player.respawnDelay (seconds)")
    extra_members.append("    float respawnIn_ = -1.0f;      // >= 0 while a respawn-policy death counts down")
    extra_members.append("    glm::vec3 spawnPoint_{16.0f, 25.0f, 16.0f};  // respawn_player target: game.json player.spawnPoint / start, set_spawn_point")
    # Optional tactical camera: combat.camera opts a game into an encounter rig.
    # Real-time games without that field keep their ordinary attached camera.
    extra_members.append('    std::string combatCameraRig_;  // optional rig while in combat (game.json combat.camera)')
    extra_members.append("    std::string preCombatRig_;      // rig to restore when the encounter ends")
    extra_members.append("    float preCombatPitch_ = -20.0f; // exploration pitch to restore after the tactical camera")
    extra_members.append("    bool wasInCombat_ = false;      // combat camera edge detection")
    # menuWorld: menu scenes with an authored world get a looping CameraPath
    # orbit behind their UI (docs/game-production/recipes/menus-and-style.md).
    extra_includes.append('#include "graphics/CameraManager.h"')
    extra_includes.append('#include "graphics/CameraRig.h"')  # TacticalRig focus framing
    extra_members.append("    Phyxel::Graphics::CameraPath menuCamPath_;  // drives the menuWorld orbit while a menu scene is up")
    extra_members.append("    bool combatLmbHeld_ = false;    // click-to-act edge detection (BG3 mouse combat)")
    # Spell hotbar (BG3 casting UI): authored spells -> combat spellbar; click a
    # slot to ARM, click an enemy to CAST (routes through castSpell instead of
    # the melee pick). Ground click with a spell armed = cancel.
    extra_includes.append('#include "core/SpellcasterComponent.h"')
    extra_includes.append('#include "core/CombatLog.h"')
    # Behavior-tree action vocabulary registered by this game (registerBehaviorActions)
    extra_includes.append('#include "ai/BTActionRegistry.h"')
    extra_includes.append('#include "ai/TacticalSpace.h"')   # LOS for the combat verbs
    extra_includes.append('#include "ai/CommandStructure.h"')
    extra_members.append("    Phyxel::AI::CommandStructure command_;  // squads + orders (game.json squad/rank)")
    extra_includes.append('#include "core/KinematicVoxelManager.h"')
    extra_includes.append('#include "core/DoorManager.h"')
    extra_includes.append('#include "core/InteractionHandler.h"')
    extra_includes.append('#include "core/interactions/DoorInteractionHandler.h"')
    extra_includes.append('#include "core/interactions/NPCInteractionHandler.h"')
    extra_includes.append('#include "core/interactions/PickupInteractionHandler.h"')
    extra_includes.append('#include "core/ItemRegistry.h"')
    extra_includes.append('#include "core/ItemPropManager.h"')
    extra_includes.append('#include "core/Decals.h"')
    extra_includes.append('#include "core/voxfound/WorldReads.h"')
    extra_includes.append('#include "core/CharacterHeldItem.h"')
    extra_includes.append('#include "scene/behaviors/CombatBehavior.h"')
    extra_includes.append('#include "scene/CharacterAppearance.h"')
    extra_includes.append('#include <glm/gtx/euler_angles.hpp>')   # eulerAngleYXZ for grip rotation
    extra_members.append("    std::unique_ptr<Phyxel::Core::KinematicVoxelManager> kinematicVoxelManager_;  // holds NPC weapon meshes")
    extra_members.append("    std::unique_ptr<Phyxel::Core::DoorManager> doorManager_;  // authored kinematic doors")
    extra_members.append("    std::unique_ptr<Phyxel::Core::ItemPropManager> itemProps_;  // game.json pickups + spawn_item")
    extra_members.append("    Phyxel::Core::InteractionHandlerRegistry interactionHandlers_;  // NPC + placed-object interaction dispatch")
    extra_members.append("    std::unique_ptr<Phyxel::ObjectTemplateManager> weaponTemplates_;  // loads the weapon .voxel models on demand")
    extra_members.append("    std::unique_ptr<Phyxel::ObjectTemplateManager> templates_;        // the whole template library (game.json templates, transition markers)")
    extra_members.append("    std::unique_ptr<Phyxel::Core::PlacedObjectManager> placedObjects_;  // placed-object registry the loader places into")
    extra_members.append("    std::unique_ptr<Phyxel::Core::ItemEffectSystem> itemEffects_;  // item flames/lights (a torch in a hand) - the editor has had this since items P2")
    extra_members.append("    std::unique_ptr<Phyxel::Core::NpcHeldItems> npcHeldItems_;     // what each NPC holds: weapon, else a carried torch (engine class shared with the editor)")
    extra_members.append("    std::unique_ptr<Phyxel::Core::CharacterHeldItem> playerHeldItem_; // visible fine-voxel player weapon + effects")
    extra_includes.append('#include "ai/ActionSystem.h"')
    extra_members.append('    Phyxel::Core::SpellcasterComponent playerCaster_;  // slots/known spells; bound to playerTurn_')
    extra_members.append('    std::unordered_map<std::string, Phyxel::Core::SpellcasterComponent> npcCasters_;  // game.json "casters": enemy/companion spell lists for CombatAI')
    extra_members.append('    std::unordered_map<std::string, Phyxel::Core::CombatTactics> npcTactics_;  // game.json "combat_ai": per-NPC tactical profile')
    extra_members.append('    std::vector<std::string> playerSpells_;  // game.json progression.spells (SpellRegistry ids)')
    extra_members.append('    std::string armedSpell_;        // spellbar-armed spell; empty = melee/move clicks')
    extra_members.append('    Phyxel::Core::EncounterInitiator encounterInitiator_;   // G-137: fights from clicks, sight and opening spells')
    extra_members.append('    std::string pendingOpeningCast_;                        // spell armed out of combat; cast on the first turn')
    # GPU debris in the SHIPPED game (DebrisInteractionPlan Phase 5): the engine's shared
    # DebrisRuntime (GameShell::debris()), configured from game.json "debris".
    extra_members.append('    Phyxel::DebrisRuntime::Config debrisConfig_;   // game.json debris.enabled (default true)')
    extra_members.append('    bool debrisSpellsBreak_ = true;                 // game.json debris.spellsBreakVoxels: damaging spells blast voxels')
    extra_members.append('    std::vector<std::string> encounterHostiles_;            // the enemy side of the running encounter')
    extra_members.append('    std::string activeEncounterId_;                         // authored start_combat encounter_id, included in combat_victory')
    extra_members.append('    float aggroClock_ = 0.0f;                               // throttle for the sight scan')
    extra_members.append('    std::unordered_set<std::string> authoredHostiles_;      // enemy-side ids of every authored start_combat (G-137)')
    extra_members.append('    void beginEncounterWith(std::vector<Phyxel::Core::CombatDirector::Combatant> combatants, const std::string& reason, const std::string& encounterId = "");')
    extra_members.append('    bool startEncounterAgainst(const std::string& npcId, const std::string& reason);')
    extra_members.append('    std::string hoveredTarget_;     // combatant under the cursor (nameplate + targeting readout)')
    extra_members.append('    int nameplateDiagFrame_ = 0;    // throttle for the nameplate diagnostic')
    extra_members.append('    bool worldOverlaysVisible_ = true; // authored cinematics can suppress world-space labels/prompts')
    extra_members.append("    Phyxel::Core::ObjectiveTracker objectiveTracker_;  // quest-log spine; game.json \"objectives\" load here")
    extra_members.append("    nlohmann::json initialObjectives_ = nlohmann::json::array();  // game.json objectives, re-added on New Game")
    extra_members.append("    void newGame();   // restart from the start scene with a fresh run (G-129)")
    extra_members.append("    Phyxel::Core::PlayerProfile playerProfile_;        // persisted to the active scene's world DB (player_state table)")
    extra_members.append("    glm::vec3 lastGameplayCameraPosition_{0.0f};         // last rig-owned pose; detached cinematics must not enter saves")
    extra_members.append("    float lastGameplayCameraYaw_ = 0.0f;")
    extra_members.append("    float lastGameplayCameraPitch_ = 0.0f;")
    extra_members.append("    bool hasGameplayCameraPose_ = false;")
    extra_members.append("    std::string loadingSceneName_;  // destination scene shown on the loading screen")
    extra_members.append("    float loadingHold_ = -1.0f;         // >= 0: loading screen held after the load until the world settles (G-115)")
    extra_members.append("    static constexpr float kSettleRadius = 64.0f;   // the settle hold waits for dirty chunks within this of the player (G-181)")
    extra_members.append("    uint64_t holdDrains0_ = 0, holdProcessed0_ = 0;  // dirty-tracker counters when the settle hold began (diagnostic)")
    extra_members.append("    static constexpr double kHoldMeshBudgetMs = 40.0;  // mesh budget per frame while the loading screen is up (G-181)")
    extra_members.append("    nlohmann::json introCard_;             // game.json \"intro\" {title, text[], button}: the story card before the first scene (G-116)")
    extra_members.append("    nlohmann::json narrative_;             // the card currently shown (ScreenState::Narrative)")
    extra_members.append("    std::string pendingRunScene_;          // the world scene the card is gating")
    extra_members.append("    std::string pendingNarrativeOutcome_;  // trigger card acknowledgement: resume/victory/credits/main_menu")
    extra_members.append("    bool introShownThisRun_ = false;       // the intro shows once per run (New Game resets it)")
    extra_members.append("    bool narrativeKeyHeld_ = false;        // edge guard for Enter / Space on the card")
    extra_members.append("    nlohmann::json partySelect_;           // the party-selection card shown (ScreenState::Narrative, screen party_select)")
    extra_members.append("    int pendingPartyPick_ = -2;            // -2 none, -1 cancelled, >= 0 the chosen row (run next frame)")
    extra_members.append("    Phyxel::Core::EquipmentScreen equipScreen_;   // show_equipment (ScreenState::Inventory, module hud_equipment)")
    extra_members.append("    bool characterKeyOpensEquipment_ = false;   // game.json hud gates a screen on equipment.open")
    extra_members.append("    Phyxel::Core::EquipmentSlots playerArmor_;   // the player's head/chest/legs/feet/off-hand slots (saved)")
    extra_members.append("    bool partySelectKeyHeld_ = false;      // edge guard for keys 1-8 on the party selection")
    extra_members.append("    bool narrativePageHeld_ = false;       // edge guard for PageUp / PageDown on the card")

    # Menu scenes (sceneType:"menu") are built on the UISystem by loadMenuInto; the SceneManager drives the flow, so
    # the built-in ScreenState shell does NOT double up on top of it (see docs/GameCreationGuide.md, "Menus").
    # Data-driven UISystem HUD + menus (custom-Vulkan, no ImGui) — see docs/HudSystem.md.
    extra_includes.append('#include "ui/MenuDefinition.h"')
    extra_includes.append('#include "core/NpcHeldItems.h"')
    extra_includes.append('#include "core/ItemEffectSystem.h"')   # loadHudInto / loadMenuInto / MenuActions
    extra_includes.append('#include "ui/UISystem.h"')
    extra_includes.append('#include "ui/HudDataContext.h"')
    extra_includes.append('#include "graphics/RaycastVisualizer.h"')   # target rings (CombatUiBg3 increment 3)
    extra_includes.append('#include "core/CurrencySystem.h"')   # wallet (CombatUiBg3 increment 4)
    extra_includes.append('#include "core/ClickToMove.h"')   # click-to-move (CombatUiBg3 increment 5, G-75)
    extra_includes.append('#include "core/HealthComponent.h"')
    extra_includes.append('#include "core/RpgItem.h"')
    extra_includes.append('#include "core/EncounterInitiator.h"')   # fights that start without a trigger (G-137)
    extra_includes.append('#include <unordered_set>')
    extra_includes.append('#include <type_traits>')
    extra_includes.append('#include "utils/VoxelRayMarch.h"')
    extra_includes.append('#include "utils/CapsuleOcclusion.h"')   # ring dots hidden behind bodies (G-138)   # combat_ai "weapon" -> damage dice
    extra_members.append("    std::function<std::optional<std::string>(const std::string&)> menuTokenResolver_;  // {{playtime}} / {{story.<var>}} in menu labels")
    extra_members.append("    bool menuSceneActive_ = false;  // a sceneType:\"menu\" scene is currently shown")
    extra_members.append("    std::string activeDataScreen_;  // which data-driven overlay is loaded: pause/intro/victory/credits (replaces ImGui ScreenState screens)")
    extra_members.append("    bool escPrev_ = false;  // ESC edge-trigger (held isKeyPressed would toggle pause every frame)")
    extra_members.append("    uint32_t escCaptureEndsSeen_ = 0;        // G-179: UISystem::keyCaptureEndCount() last frame")
    extra_members.append("    bool     escCaptureEndedThisFrame_ = false;")
    extra_members.append("    float lastDt_ = 0.0f;           // last frame dt, for menu animations in onRender")
    extra_members.append("    bool authoredCameraMode_ = false;  // game.json camera block carries an explicit \"mode\"")

    # Declared UNCONDITIONALLY, like dialogueSystem_ below: onInitialize constructs them in every shell, so a shell
    # generated without a game definition did not compile ("'entityRegistry_' / 'npcManager_' /
    # 'interactionManager_': undeclared identifier", found 2026-12-19).
    extra_includes.append('#include "core/EntityRegistry.h"')
    extra_includes.append('#include "core/NPCManager.h"')
    extra_members.append("    std::unique_ptr<Phyxel::Core::EntityRegistry> entityRegistry_;")
    extra_members.append("    std::unique_ptr<Phyxel::Core::NPCManager> npcManager_;")

    # The dialogue/speech members are declared UNCONDITIONALLY: the GameShell override
    # `apiDialogueSystem()` that returns `dialogueSystem_` is always emitted, so a shell
    # regenerated without a game definition (`--force` alone, 2026-09-11) did not compile
    # ("'dialogueSystem_': undeclared identifier"). Construction stays conditional; the
    # override then returns null, which the API reports honestly.
    extra_includes.append('#include "ui/DialogueSystem.h"')
    extra_includes.append('#include "ui/SpeechBubbleManager.h"')
    extra_members.append("    std::unique_ptr<Phyxel::UI::DialogueSystem> dialogueSystem_;")
    extra_members.append("    std::unique_ptr<Phyxel::UI::SpeechBubbleManager> speechBubbleManager_;")
    extra_includes.append('#include "story/StoryEngine.h"')   # unconditional: the shell uses it in every build
    extra_members.append("    std::unique_ptr<Phyxel::Story::StoryEngine> storyEngine_;")

    # Interaction manager for E-key NPC interaction
    extra_includes.append('#include "core/InteractionManager.h"')
    extra_members.append("    std::unique_ptr<Phyxel::Core::InteractionManager> interactionManager_;")

    # AI conversation service (always available — uses API key from settings/env)
    extra_includes.append('#include "ai/AIConversationService.h"')
    extra_includes.append('#include "core/GameSettings.h"')
    extra_includes.append('#include "core/PlayerProgression.h"')   # award_xp / set_xp / level_up_player
    extra_members.append("    std::unique_ptr<Phyxel::AI::AIConversationService> aiConversationService_;")
    extra_members.append("    Phyxel::Core::GameSettings settings_;")

    extra_includes.append('#include "core/ObjectTemplateManager.h"')
    extra_includes.append('#include "core/PlacedObjectManager.h"')

    includes_str = "\n".join(sorted(set(extra_includes)))
    members_str = "\n".join(extra_members)

    # Build header file (no textwrap.dedent — control indentation directly)
    header_lines = [
        "#pragma once",
        '#include "core/GameShell.h"',
        '#include "core/EngineRuntime.h"',
        '#include "scene/Entity.h"',
        *sorted(set(extra_includes)),
        "#include <memory>",
        "#include <thread>",
        "#include <vector>",
        "#include <unordered_map>",
        "",
        "// GameShell is the engine-side base for standalone games: it owns the",
        "// gameplay camera + character control loop (rig/scheme resolved from each",
        "// scene's camera block) so this scaffold stays thin and engine fixes",
        "// propagate on rebuild. See docs/CameraControlSystem.md.",
        f"class {class_name} : public Phyxel::Core::GameShell {{",
        "public:",
        f"    bool onInitialize(Phyxel::Core::EngineRuntime& engine) override;",
        f"    void onUpdate(Phyxel::Core::EngineRuntime& engine, float dt) override;",
        f"    void onRender(Phyxel::Core::EngineRuntime& engine) override;",
        f"    void onHandleInput(Phyxel::Core::EngineRuntime& engine) override;",
        f"    void onShutdown() override;",
        f"    void endSettleHold();   // ends the loading-screen settle hold on every exit path (G-181)",
        f"    void beginRun(const std::string& worldScene);   // New Game: the intro card first, then the scene (G-116)",
        f"    void continueNarrative();                        // the card's acknowledgement (button / Enter / Space)",
        "",
        "    // No authored camera.mode: a third-person rig, as this shell labels the camera (setMode(ThirdPerson) at",
        "    // load) and as the editor shows it. GameShell's own default is first_person, so a game without a camera",
        "    // block ran an eye-level rig reported as third_person, its player hidden (2026-12-28 launch check).",
        "    std::string defaultRigName() const override { return \"third_person\"; }",
        "",
        "    // Expose this game's subsystems to the opt-in standalone test API",
        "    // (GameShell::startTestApi, dev/test only). Null hooks stay 'not available'.",
        "    Phyxel::Graphics::RenderCoordinator* apiRenderCoordinator() override { return renderCoordinator_.get(); }",
        "    Phyxel::UI::GameScreen* apiScreen() override { return &screen_; }",
        "    Phyxel::Core::TriggerSystem* apiTriggerSystem() override { return &triggers_; }",
        "    nlohmann::json apiWorldHealth() override { return lastWorldHealth_; }",
        "    nlohmann::json apiCameraValidation() override { return lastCameraValidation_; }",
        "    Phyxel::Scene::AnimatedVoxelCharacter* apiPlayer() override { return playerCharacter_; }",
        "    Phyxel::Core::CombatDirector*       apiCombatDirector() override { return &combatDirector_; }",
        "    Phyxel::Core::CombatAISystem*       apiCombatAI() override       { return &combatAI_; }",
        "    Phyxel::Core::CombatSystem*         apiCombatSystem() override   { return combatSystem_.get(); }",
        "    Phyxel::Core::PlayerTurnController* apiPlayerTurn() override     { return &playerTurn_; }",
        "    Phyxel::Core::RealTimePlayerCombat* apiRealTimePlayerCombat() override { return &realTimePlayerCombat_; }",
        "    Phyxel::Core::PartyCommandController* apiPartyCommands() override { return &partyCommands_; }",
        "    Phyxel::Core::CinematicTimeline* apiCinematicTimeline() override { return &cinematicTimeline_; }",
        "    Phyxel::Core::PathMotion*        apiPathMotion() override        { return &pathMotion_; }",
        "    Phyxel::Core::NpcMoveOrders*     apiNpcMoves() override          { return &npcMoves_; }",
        "    Phyxel::Core::SubtitleQueue*     apiSubtitles() override         { return &subtitles_; }",
        "    Phyxel::Core::VideoPlayback*     apiVideo() override             { return &video_; }",
        "    Phyxel::Core::ClickToMove*          apiClickToMove() override    { return &clickToMove_; }",
        "    Phyxel::Core::CharacterSheet*       apiPlayerSheet() override    { return &playerSheet_; }",
        "    Phyxel::Core::Party*                apiParty() override          { return &rpgParty_; }",
        "    Phyxel::Core::ObjectiveTracker*     apiObjectiveTracker() override { return &objectiveTracker_; }",
        "    Phyxel::Core::Inventory*            apiInventory() override      { return &inventory_; }",
        "    Phyxel::Core::LootContainerManager* apiLootContainers() override { return &lootContainers_; }",
        "    Phyxel::Core::WorldFixtures*        apiWorldFixtures() override  { return &worldFixtures_; }",
        "    Phyxel::Core::AmbientEmitters*      apiAmbientEmitters() override { return engine_ ? engine_->getAmbientEmitters() : nullptr; }",
        "    Phyxel::Core::AmbientVfx*           apiAmbientVfx() override      { return engine_ ? engine_->getAmbientVfx() : nullptr; }",
        "    void apiSaveProfile() override { savePlayerProfile(); }",
        "    Phyxel::UI::DialogueSystem*         apiDialogueSystem() override { return dialogueSystem_.get(); }",
        "    Phyxel::Core::InteractionManager*   apiInteractionManager() override { return interactionManager_.get(); }",
        "    Phyxel::Core::DoorManager*          apiDoorManager() override { return doorManager_.get(); }",
        "    Phyxel::Core::KinematicVoxelManager* apiKinematicVoxelManager() override { return kinematicVoxelManager_.get(); }",
        "    Phyxel::Core::NpcHeldItems*         apiNpcHeldItems() override { return npcHeldItems_.get(); }",
        "    Phyxel::Core::CharacterHeldItem*    apiPlayerHeldItem() override { return playerHeldItem_.get(); }",
        "    Phyxel::Core::ItemEffectSystem*     apiItemEffects() override { return itemEffects_.get(); }",
        "    Phyxel::Core::RangedWeaponSystem*   apiRangedWeapons() override { return rangedWeapons_.get(); }",
        *([
            "    Phyxel::Core::EntityRegistry* apiEntityRegistry() override { return entityRegistry_.get(); }",
            "    Phyxel::Core::NPCManager* apiNPCManager() override { return npcManager_.get(); }",
        ]),
        "",
        "private:",
        f"    bool loadGameDefinition(Phyxel::Core::EngineRuntime& engine);",
        f"    void loadSceneWorldCollections(const nlohmann::json& def);  // a world scene's lights/emitters/VFX/fixtures/containers",
        f"    Phyxel::Scene::Entity* spawnEntity(const std::string& type, const glm::vec3& pos, const std::string& animFile);",
        f"    void updateCursorMode(Phyxel::Core::EngineRuntime& engine);",
        f"    void savePlayerProfile();   // camera+health -> active scene world DB",
        f"    bool loadPlayerProfile();   // world DB -> camera+health (boot / save points)",
        f"    nlohmann::json writeSaveSlot(const std::string& slot, const std::string& name);  // core/SaveSlots.h",
        f"    nlohmann::json loadSaveSlot(const std::string& slotOrIndex);  // another scene: changes there first",
        f"    std::string pendingSlotLoad_;   // a slot saved in another scene, loaded when that scene is ready",
        f"    std::function<void()> pendingMenuReload_;   // rebuild a menu outside its widget callback (deleted slot)",
        f"    void applyAudioSettings();  // settings_ volumes -> EngineRuntime AudioSystem",
        f"    void applyPlayerDisplaySettings();  // settings_ shadows / grass / swapMouseButtons -> renderer + input",
        f"    void fillSettingsActions(Phyxel::UI::MenuActions& a);  // settings widgets <-> settings_ (live)",
        f"    void grantXP(int xp, const char* why);  // awardXP + level-up log/event",
        f"    void faceToward(Phyxel::Scene::AnimatedVoxelCharacter* ch, const glm::vec3& at);",
        f"    void playCastVisual(const std::string& spellId, const glm::vec3& targetPos, std::function<void()> onRelease);",
        f"    void playCastVisualFor(Phyxel::Scene::AnimatedVoxelCharacter* caster, const std::string& spellId, const glm::vec3& targetPos, std::function<void()> onRelease);",
        f"    bool fireRangedWeapon(const std::string& sourceId, const std::string& weaponId, const std::string& targetId);",
        f"    void setArmedSpell(const std::string& id);  // spellbar arm/disarm + button highlight",
        f"    void registerBehaviorActions();  // this game's BT action verbs (BTActionRegistry)",
        f"    void installDoctrine();          // how this game's officers decide",
        f"    void updateCommand(float dt);    // per-frame squad situation + orders",
        f"    void refreshSpellbar();  // repaint labels/slot counts/enabled state from live caster state",
        f"    bool fireActionSlot(int slot);   // G-150: what a bar click or keybind 1-9,0,-,= does",
        f"    void ensureDefaultActionBar();   // G-150: first-run layout; never overwrites the player's",
        f"    void onActionBarDrop(const Phyxel::UI::HudRecord& r);  // G-150: a drag landed on the bar",
        f"    Phyxel::Scene::AnimatedVoxelCharacter* characterOf(const std::string& entityId);",
        f"    void faceCombatants();  // everyone faces the nearest opposing-side combatant",
        "",
        "    float elapsed_ = 0.0f;",
        f"    Phyxel::Core::EngineRuntime* engine_ = nullptr;",
        *extra_members,
        "};",
        "",
    ]
    files[f"{class_name}.h"] = "\n".join(header_lines)

    # ── Implementation ──────────────────────────────────────────────────
    # Without a definition the C++ is generated as for a minimal one: the definition-less branch of the generator had
    # rotted (members used but not declared - it did not compile, found 2026-12-19). game.json is still only written
    # when a definition is given.
    files[f"{class_name}.cpp"] = _generate_game_cpp(class_name, game_definition or {"name": name})

    # ── main.cpp ────────────────────────────────────────────────────────
    files["main.cpp"] = textwrap.dedent(f"""\
        #include "{class_name}.h"
        #include "core/EngineRuntime.h"
        #include "core/EngineConfig.h"
        #include "core/AudioSystem.h"
        #include "utils/Logger.h"

        #include <cstdlib>
        #include <string>

        int main(int argc, char* argv[]) {{
            // Write a log next to the exe so a packaged game that exits early is
            // diagnosable (boot errors land in {name_lower}.log instead of nowhere).
            Phyxel::Utils::Logger::enableFileOutput(true, "{name_lower}.log");
            LOG_INFO("main", "{name} starting");

            Phyxel::Core::EngineConfig config;
            Phyxel::Core::EngineConfig::loadFromFile("engine.json", config);

            // DEV/TEST ONLY: `--test` (or `--api`) [port] enables the in-game HTTP
            // API so an automated harness (game-production validators / adversarial
            // playtest) can drive + observe THIS real build. Off by default — never
            // pass it in a build a player runs. Binds to localhost.
            for (int i = 1; i < argc; ++i) {{
                std::string a = argv[i];
                if (a == "--test" || a == "--api") {{
                    config.testApiEnabled = true;
                    if (i + 1 < argc && argv[i + 1][0] != '-') config.apiPort = std::atoi(argv[++i]);
                }}
                // --mute: silence the device output (automated runs and smoke tests; editor parity).
                if (a == "--mute") Phyxel::Core::AudioSystem::setOutputMuted(true);
                Phyxel::DebrisRuntime::handleArg(a);   // --disable-gpu-debris (tests the loud-off path)
            }}

            // docs/VoxelFoundationPlan.md step 7 D3-core: the switched world (1/8 m) -- read game.json's boot
            // mode BEFORE the runtime initializes (a switched game never loads today's chunks).
            Phyxel::Core::GameShell::voxFoundPreInit("game.json");

            Phyxel::Core::EngineRuntime engine;
            if (!engine.initialize(config)) {{
                LOG_ERROR("main", "Failed to initialize engine");
                return 1;
            }}

            {class_name} game;
            engine.run(game);
            return 0;
        }}
    """)

    # ── engine.json ─────────────────────────────────────────────────────
    # NOTE: per-project API/MCP port + the Claude workflow files (.mcp.json,
    # .phyxel/config.json, CLAUDE.md) are written by `phyxel link` below — the single
    # canonical, path-free wiring (see docs/GameDevWorkflow.md). Do NOT duplicate that
    # here (a parallel scheme collides with `phyxel link`).
    engine_cfg = {
        "window": {"width": 1280, "height": 720, "title": name},
        "rendering": {
            "max_chunk_render_distance": 96.0,
            "chunk_inclusion_distance": 128.0,
        },
    }
    files["engine.json"] = json.dumps(engine_cfg, indent=2) + "\n"

    # Write all files
    for filename, content in files.items():
        filepath = output_dir / filename
        filepath.write_text(content, encoding="utf-8")

    # Copy game.json if provided
    if game_definition:
        game_json_path = output_dir / "game.json"
        # G-165: a shipped game gets a running day/night cycle unless its definition says
        # otherwise. 1200 s (20 real minutes) per day is the Minecraft convention, the most
        # widely known voxel-game day length; timeOfDay 9 starts play in the morning. Both are
        # tunables, not measurements.
        game_definition.setdefault("dayNight", {"enabled": True, "timeOfDay": 9.0,
                                                "dayLengthSeconds": 1200})
        game_json_path.write_text(json.dumps(game_definition, indent=2), encoding="utf-8")

    # Create placeholder directories
    (output_dir / "worlds").mkdir(exist_ok=True)
    (output_dir / "shaders").mkdir(exist_ok=True)
    (output_dir / "resources" / "textures").mkdir(parents=True, exist_ok=True)

    # Wire the Claude game-dev workflow (per-project port + .mcp.json + CLAUDE.md) via
    # the canonical `phyxel link` — single source of truth, path-free/portable (see
    # docs/GameDevWorkflow.md). Degrades to an instruction if the CLI isn't installed.
    import subprocess
    linked = False
    phyxel_exe = shutil_which_for_link("phyxel") if link else None
    if phyxel_exe:
        try:
            r = subprocess.run([phyxel_exe, "link", str(output_dir)],
                               capture_output=True, text=True, timeout=30)
            if r.returncode == 0:
                linked = True
                if r.stdout.strip():
                    print(r.stdout.strip())
            else:
                print(f"  (phyxel link failed: {r.stderr.strip()})")
        except Exception as e:
            print(f"  (phyxel link error: {e})")

    # For multi-scene definitions, list expected scene databases
    if game_definition and "scenes" in game_definition:
        scenes = game_definition["scenes"]
        print(f"  Multi-scene game detected with {len(scenes)} scene(s).")
        world_scenes = [s for s in scenes if s.get("sceneType", "world") != "menu"]
        print(f"  Each world scene needs a pre-baked world database in worlds/:")
        for scene in world_scenes:
            db_name = scene.get("worldDatabase", f"worlds/{scene['id']}.db")
            db_file = Path(db_name).name
            print(f"    - worlds/{db_file}")

        # Menu-scene pattern guidance — the generated standalone renders menu scenes
        # on the UISystem (loadMenuInto) instead of the built-in ScreenState shell, but the
        # author still needs to pick ONE pattern (see docs/GameCreationGuide.md).
        menu_scenes = [s for s in scenes if s.get("sceneType") == "menu"]
        start_scene = game_definition.get("startScene", "")
        start_def = next((s for s in scenes if s.get("id") == start_scene), None)
        if menu_scenes:
            print()
            print(f"  NOTE: {len(menu_scenes)} menu scene(s) detected "
                  f"({', '.join(s.get('id', '?') for s in menu_scenes)}).")
            print( "        The standalone renders the active menu scene and hides the")
            print( "        built-in Intro/MainMenu shell so they don't double up.")
            if start_def is not None and start_def.get("sceneType") != "menu":
                print( "        startScene is a WORLD scene -> the built-in shell drives;")
                print( "        end the game with show_victory/show_credits triggers, OR")
                print( "        set startScene to a menu scene to use your menu scenes.")
            print( "        See docs/GameCreationGuide.md -> 'Menus & Win/Lose Screens'.")

    print(f"Created project '{name}' in {output_dir}")
    print()
    if linked:
        print("  Claude game-dev workflow wired (own engine port + .mcp.json + CLAUDE.md via")
        print("  `phyxel link`). Open a Claude session in this folder and it auto-targets this")
        print("  project's engine instance (no collision with other sessions).")
    else:
        print("  Game-dev workflow NOT wired — the `phyxel` CLI isn't installed. Enable it once")
        print("  per machine (see docs/GameDevWorkflow.md 'Per-machine setup'):")
        print("    pip install -e <engine>/tools/phyxel-cli && phyxel init --home <engine>")
        print(f"  then:  phyxel link \"{output_dir}\"")
    print()
    print("Next steps:")
    print(f"  1. Copy required assets (shaders, textures) from the Phyxel engine")
    print(f"  2. Pre-bake the world:  python tools/package_game.py {name} --prebake-world")
    print(f"  3. Build:")
    print(f"       cd {output_dir}")
    print(f"       cmake -B build -S .")
    print(f"       cmake --build build --config Debug")
    print(f"       .\\build\\Debug\\{name}.exe")


def _generate_game_cpp(class_name: str, game_def: dict | None) -> str:
    """Generate the game implementation C++ file."""
    # Tagline for the intro/credits screens: the game definition's description,
    # escaped for use inside a C++ string literal.
    # {{tagline}} on the intro / credits screens (G-184): game.json "tagline", else the FIRST
    # SENTENCE of the description, capped at 110 chars - the screens give it two 900 px lines
    # (16 px/char). Ravenmere's 242-char description drew six lines over the Continue button.
    _gd = game_def or {}
    game_tagline = str(_gd.get("tagline", "") or "").strip()
    if not game_tagline:
        _desc = str(_gd.get("description", "") or "A Phyxel game").strip()
        _m = re.match(r"(.+?[.!?])(\s|$)", _desc)
        game_tagline = _m.group(1) if _m else _desc
    if len(game_tagline) > 110:
        game_tagline = game_tagline[:107].rsplit(" ", 1)[0] + "..."
    game_tagline = game_tagline.replace("\\", "\\\\").replace('"', '\\"')

    # ── Data-driven HUD wiring (UISystem, no ImGui) ─────────────────────
    # Built as a NORMAL string (not inside the cpp f-string) so its C++ braces need
    # no doubling, then injected via {hud_setup}. A DialogueSystem exists whenever a
    # game definition is loaded (see create_project: member added when game_definition),
    # so dialogue providers are emitted iff game_def is present. player health is
    # always available (playerCharacter_ is an unconditional member).
    has_dialogue = bool(game_def)
    dialogue_providers = ""
    if has_dialogue:
        dialogue_providers = """
                hud.setFloat("dialogue.active", [this]() {
                    return (dialogueSystem_ && dialogueSystem_->isActive() && !dialogueSystem_->isAIConversation()) ? 1.0f : 0.0f;
                });
                hud.setFloat("dialogue.waiting", [this]() {
                    return (dialogueSystem_ && dialogueSystem_->getState() == Phyxel::UI::DialogueState::WaitingForInput &&
                            !dialogueSystem_->isAutoAdvancing()) ? 1.0f : 0.0f;
                });
                hud.setText("dialogue.speaker", [this]() {
                    return dialogueSystem_ ? dialogueSystem_->getCurrentSpeaker() : std::string();
                });
                hud.setText("dialogue.text", [this]() {
                    return dialogueSystem_ ? dialogueSystem_->getRevealedText() : std::string();
                });
                hud.setList("dialogue.choices", [this]() {
                    std::vector<Phyxel::UI::HudRecord> rows;
                    if (!dialogueSystem_ || dialogueSystem_->getState() != Phyxel::UI::DialogueState::ChoiceSelection) return rows;
                    const auto& ch = dialogueSystem_->getAvailableChoices();
                    for (size_t i = 0; i < ch.size(); ++i) {
                        Phyxel::UI::HudRecord r;
                        r.texts["label"] = "[" + std::to_string(i + 1) + "] " + ch[i].text;
                        r.texts["text"] = ch[i].text;
                        r.texts["index"] = std::to_string(i);
                        rows.push_back(std::move(r));
                    }
                    return rows;
                });
                // Mouse selection: a choice row with actionBind "dialogue.choose" picks choice `index` (editor parity).
                hud.setAction("dialogue.choose", [this](const Phyxel::UI::HudRecord& r) {
                    auto it = r.texts.find("index");
                    if (!dialogueSystem_ || it == r.texts.end()) return;
                    if (dialogueSystem_->getState() != Phyxel::UI::DialogueState::ChoiceSelection) return;
                    try { dialogueSystem_->selectChoice(std::stoi(it->second)); } catch (...) {}
                });"""
    hud_setup = """
            // Data-driven HUD on the UISystem (custom-Vulkan, no ImGui): init the
            // UISystem and register the data providers this game supplies. The HUD
            // PANELS are loaded later in loadGameDefinition(), once game.json is
            // parsed, so a game's own "hud" block can override the engine default
            // (resources/ui/default_hud.json). See docs/HudSystem.md.
            renderCoordinator_->initUISystem();
            {
                // G-172: XP bar + level readout, published by the ENGINE shell so every game
                // gets one. Kills and objectives already awarded XP through
                // CharacterProgression; nothing showed it, so to a player it looked like no
                // XP existed at all.
                publishProgressionHud();
                publishPartyHud();   // G-161: who is travelling with you
                publishJournalHud(); // G-168: the quest journal window (L)
                {   // HUD `minimap` widget data (EndarSpire2 2026-12-31, editor parity)
                    Phyxel::UI::MinimapSources ms;
                    ms.player = [this](glm::vec3& p, float& heading) {
                        if (!playerCharacter_) return false;
                        p = playerCharacter_->getPosition();
                        const glm::vec3 f = playerCharacter_->getForwardDirection();
                        heading = glm::degrees(std::atan2(f.x, f.z));
                        if (heading < 0.0f) heading += 360.0f;
                        return true;
                    };
                    ms.npcs = [this]() { return npcManager_.get(); };
                    ms.locations = [this]() { return engine_ ? engine_->getLocationRegistry() : nullptr; };
                    Phyxel::UI::registerMinimapHud(renderCoordinator_->hudData(), std::move(ms));
                }
                {
                    // The party queue as HUD data + button actions, same as the editor (ui/PartyQueueHud.h).
                    Phyxel::UI::PartyQueueHudHost pq;
                    pq.commands = [this]() { return &partyCommands_; };
                    pq.paused = [this]() { return realTimePlayerCombat_.paused(); };
                    pq.setPaused = [this](bool on) {
                        if (realTimePlayerCombat_.paused() == on) return;
                        realTimePlayerCombat_.setPaused(on);
                        triggers_.onEvent(on ? "combat_auto_paused" : "combat_resumed",
                                          {{"reason", "hud"}, {"round", partyCommands_.round()}});
                    };
                    pq.displayName = [](const std::string& id) { return id.rfind("npc_", 0) == 0 ? id.substr(4) : id; };
                    Phyxel::UI::registerPartyQueueHud(renderCoordinator_->hudData(), std::move(pq));
                }
                {
                    // The monitor's window sizes for a project's resolution list (same as the editor); a pick is
                    // saved and applied to the window.
                    Phyxel::UI::DisplayModesHost dm;
                    dm.current = [this]() { return std::pair<int, int>{settings_.resolutionWidth, settings_.resolutionHeight}; };
                    dm.select = [this](int w, int h) {
                        settings_.resolutionWidth = w;
                        settings_.resolutionHeight = h;
                        if (auto* win = engine_ ? engine_->getWindowManager() : nullptr) win->setSize(w, h);
                        settings_.saveToFile("settings.json");
                        triggers_.onEvent("setting_changed", {{"key", "resolution"}, {"width", w}, {"height", h}});
                    };
                    Phyxel::UI::registerDisplayModesHud(renderCoordinator_->hudData(), std::move(dm));

                    // Key rebinding for a project's key-map screen (same module as the editor).
                    Phyxel::UI::KeybindingHost kb;
                    kb.settings = [this]() -> Phyxel::Core::GameSettings* { return &settings_; };
                    kb.input = [this]() { return engine_ ? engine_->getInputManager() : nullptr; };
                    kb.ui = [this]() -> Phyxel::UI::UISystem* { return renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr; };
                    kb.save = [this] { settings_.saveToFile("settings.json"); };
                    kb.notify = [this](const std::string& ev, const std::string& action) {
                        triggers_.onEvent(ev, {{"action", action}});
                    };
                    Phyxel::UI::registerKeybindingHud(renderCoordinator_->hudData(), std::move(kb));
                }
                // "story.<name>": any story variable, for data-authored setup menus (shared with the editor).
                Phyxel::UI::registerStoryHud(renderCoordinator_->hudData(), [this]() -> Phyxel::Story::WorldState* {
                    return storyEngine_ ? &storyEngine_->getWorldState() : nullptr;
                });
                Phyxel::UI::registerSaveHud(renderCoordinator_->hudData(),
                    [] { return Phyxel::Core::AssetManager::instance().projectDir(); });
                auto& hud = renderCoordinator_->hudData();
                hud.setText("player.goldText", [this]() {{ return wallet_.gold > 0 || wallet_.silver > 0 || wallet_.copper > 0 ? wallet_.toString() : std::string("0 gp"); }});
                // Compass (G-117): heading from the camera (0 = north = +z, 90 = east = +x); the
                // engine's camera front is (cos yaw, ., sin yaw), so the bearing is 90 - yaw.
                hud.setFloat("compass.heading", [this]() {
                    auto* cam = engine_ ? engine_->getCamera() : nullptr;
                    float b = cam ? 90.0f - cam->getYaw() : 0.0f;
                    b = std::fmod(b, 360.0f); if (b < 0.0f) b += 360.0f;
                    return b;
                });
                // Points of interest: every scene exit (named after the scene it leads to) and
                // every authored location, as bearings from the player. No quest markers.
                hud.setList("compass.poi", [this]() {
                    std::vector<Phyxel::UI::HudRecord> rows;
                    if (!playerCharacter_) return rows;
                    const glm::vec3 me = playerCharacter_->getPosition();
                    auto bearingTo = [&](const glm::vec3& p) {
                        float b = glm::degrees(std::atan2(p.x - me.x, p.z - me.z));
                        if (b < 0.0f) b += 360.0f; return b;
                    };
                    auto* smgr = engine_ ? engine_->getSceneManager() : nullptr;
                    for (const auto& ex : triggers_.exitRegions()) {
                        const auto& r = ex.region;
                        if (!r.contains("from") || !r.contains("to")) continue;
                        const glm::vec3 c((r["from"].value("x", 0.0f) + r["to"].value("x", 0.0f)) * 0.5f, me.y,
                                          (r["from"].value("z", 0.0f) + r["to"].value("z", 0.0f)) * 0.5f);
                        std::string label = ex.targetScene;
                        if (smgr) if (const auto* sc = smgr->findScene(ex.targetScene)) if (!sc->name.empty()) label = sc->name;
                        Phyxel::UI::HudRecord rec; rec.texts["label"] = label; rec.floats["bearing"] = bearingTo(c);
                        rows.push_back(std::move(rec));
                    }
                    if (auto* locs = engine_ ? engine_->getLocationRegistry() : nullptr)
                        for (const auto& [lid, loc] : locs->getAllLocations()) {
                            Phyxel::UI::HudRecord rec; rec.texts["label"] = loc.name.empty() ? lid : loc.name;
                            rec.floats["bearing"] = bearingTo(loc.position); rows.push_back(std::move(rec));
                        }
                    return rows;
                });
                hud.setFloat("player.health", [this]() {
                    auto* hc = playerCharacter_ ? playerCharacter_->getHealthComponent() : nullptr;
                    return hc ? hc->getHealth() : 100.0f;
                });
                hud.setFloat("player.maxHealth", [this]() {
                    auto* hc = playerCharacter_ ? playerCharacter_->getHealthComponent() : nullptr;
                    return hc ? hc->getMaxHealth() : 100.0f;
                });

                // Combat panels (initiative order, turn label, action budget, hit
                // chance) — the same providers the editor registers, wired to the
                // standalone's own combat stack. Hidden until combat.inCombat flips.
                hud.setFloat("combat.inCombat",         [this]{ return combatDirector_.inCombat() ? 1.0f : 0.0f; });
                hud.setFloat("combat.turnOrderActive",  [this]{ return combatDirector_.turnOrderActive() ? 1.0f : 0.0f; });
                hud.setFloat("combat.playerTurnActive", [this]{ return playerTurn_.isPlayerTurnActive() ? 1.0f : 0.0f; });
                // The action bar also shows OUT of combat (spells only): arm one, click a
                // hostile, and the fight opens with it (G-137).
                hud.setFloat("actionbar.visible", [this]{
                    if (playerTurn_.isPlayerTurnActive()) return 1.0f;
                    const bool talking = dialogueSystem_ && dialogueSystem_->isActive();
                    return (!combatDirector_.inCombat() && !talking && !playerSpells_.empty()) ? 1.0f : 0.0f;
                });
                hud.setText ("combat.roundText", [this]{
                    if (combatDirector_.mode() == Phyxel::Core::CombatMode::RealTime) {{
                        return std::string(realTimePlayerCombat_.paused() ? "PAUSED" : "COMBAT") +
                               " - " + partyCommands_.selectedMember() + " - Queue " +
                               std::to_string(partyCommands_.totalQueuedCount());
                    }}
                    char buf[32];
                    snprintf(buf, sizeof(buf), "COMBAT - Round %d", combatDirector_.currentRound());
                    return std::string(buf);
                });
                hud.setText ("combat.turnLabel", [this]{
                    if (combatDirector_.mode() == Phyxel::Core::CombatMode::RealTime) {{
                        const auto& events = partyCommands_.events();
                        return events.empty() ? std::string("K select  F attack  Z ability  H item")
                                              : events.back().message;
                    }}
                    if (combatDirector_.isPlayerTurn()) return std::string("YOUR TURN");
                    std::string id = combatDirector_.currentEntityId();
                    return id.empty() ? std::string("") : (id + "'s Turn");
                });
                hud.setText ("combat.budgetText", [this]{
                    const auto* b = playerTurn_.budget();
                    if (!b) return std::string("");
                    char buf[64];
                    snprintf(buf, sizeof(buf), "Action:%s  Bonus:%s  Move:%.1f",
                             b->action ? "Y" : "-", b->bonusAction ? "Y" : "-",
                             playerTurn_.movementRemainingUnits());
                    return std::string(buf);
                });
                // One line that tells the player what to do (the manual test of 2026-09-11:
                // "I have no idea how to actually do an attack").
                hud.setText ("combat.hintText", [this]() -> std::string {{
                    if (!combatDirector_.inCombat())
                        return armedSpell_.empty() ? std::string("Arm a spell, then click a foe to open the fight with it")
                                                   : "Cast " + armedSpell_ + ": click a foe to start the fight (click elsewhere to cancel)";
                    if (!playerTurn_.isPlayerTurnActive()) return "Enemy turn...";
                    if (!playerTurn_.approachTarget().empty()) return "Closing in on " + playerTurn_.approachTarget().substr(playerTurn_.approachTarget().rfind("npc_", 0) == 0 ? 4 : 0) + "...";
                    if (!armedSpell_.empty()) return "Cast " + armedSpell_ + ": click a target (click elsewhere to cancel)";
                    if (!hoveredTarget_.empty()) return "Click to attack " + (hoveredTarget_.rfind("npc_", 0) == 0 ? hoveredTarget_.substr(4) : hoveredTarget_);
                    if (!playerTurn_.selectedTarget().empty()) return "Target: " + playerTurn_.selectedTarget().substr(playerTurn_.selectedTarget().rfind("npc_", 0) == 0 ? 4 : 0) + "  -  Attack, or click the ground to move";
                    return "Your turn: click an enemy to attack, the ground to move";
                }});
                hud.setText ("combat.hitChanceText", [this]{
                    const std::string& tgt = playerTurn_.selectedTarget();
                    if (tgt.empty()) return std::string("");
                    char buf[96];
                    snprintf(buf, sizeof(buf), "%s: %.0f%% to hit (AC %d)%s",
                             tgt.c_str(), playerTurn_.hitChanceVs(tgt) * 100.0f, playerTurn_.targetAC(tgt),
                             playerTurn_.inReachOf(tgt) ? "" : "  [out of reach]");
                    return std::string(buf);
                });
                hud.setList("combat.turn_order", [this]() {
                    std::vector<Phyxel::UI::HudRecord> rows;
                    const auto& tracker = combatDirector_.initiative();
                    if (!tracker.isCombatActive()) return rows;
                    const std::string& cur = combatDirector_.currentEntityId();
                    for (const auto& p : tracker.turnOrder()) {
                        Phyxel::UI::HudRecord r;
                        float hp = 0.0f, maxHp = 1.0f;
                        if (entityRegistry_) {
                            if (auto* e = entityRegistry_->getEntity(p.entityId)) {
                                if (auto* hc = e->getHealthComponent()) { hp = hc->getHealth(); maxHp = hc->getMaxHealth(); }
                            }
                        }
                        bool active = (p.entityId == cur);
                        r.floats["hp"] = hp;
                        r.floats["maxHp"] = maxHp;
                        r.floats["hpFrac"] = (maxHp > 0.0f) ? hp / maxHp : 0.0f;
                        r.floats["active"] = active ? 1.0f : 0.0f;
                        r.texts["name"] = p.entityId;
                        char buf[64];
                        snprintf(buf, sizeof(buf), "%s%s [%d]  %d/%d",
                                 active ? "> " : "  ", p.entityId.c_str(), p.initiativeRoll,
                                 (int)(hp + 0.5f), (int)(maxHp + 0.5f));
                        r.texts["label"] = buf;
                        rows.push_back(std::move(r));
                    }
                    return rows;
                });

                // Objectives (quest log) — [x] when complete; .any gates visibility.
                hud.setFloat("objectives.any", [this] {
                    for (const auto* o : objectiveTracker_.getAllObjectives())
                        if (o && !o->hidden && o->status != Phyxel::Core::Objective::Status::Failed) return 1.0f;
                    return 0.0f;
                });
                hud.setList("objectives", [this]() {
                    std::vector<Phyxel::UI::HudRecord> rows;
                    for (const auto* o : objectiveTracker_.getAllObjectives()) {
                        if (!o || o->hidden || o->status == Phyxel::Core::Objective::Status::Failed) continue;
                        bool done = (o->status == Phyxel::Core::Objective::Status::Completed);
                        Phyxel::UI::HudRecord r;
                        r.texts["label"] = std::string(done ? "[x] " : "[ ] ") + o->title;
                        r.floats["complete"] = done ? 1.0f : 0.0f;
                        rows.push_back(std::move(r));
                    }
                    return rows;
                });
                // Compact trackers can bind only the currently actionable
                // objectives while the full quest-log binding above retains
                // completed history for the engine default HUD and journal.
                hud.setFloat("objectives.activeAny", [this] {
                    for (const auto* o : objectiveTracker_.getAllObjectives())
                        if (o && !o->hidden && o->status == Phyxel::Core::Objective::Status::Active) return 1.0f;
                    return 0.0f;
                });
                hud.setList("objectives.active", [this]() {
                    std::vector<Phyxel::UI::HudRecord> rows;
                    for (const auto* o : objectiveTracker_.getAllObjectives()) {
                        if (!o || o->hidden || o->status != Phyxel::Core::Objective::Status::Active) continue;
                        Phyxel::UI::HudRecord r;
                        r.texts["label"] = o->title;
                        rows.push_back(std::move(r));
                    }
                    return rows;
                });

                // Hotbar — first 9 slots, icon from the item's top-face texture.
                hud.setFloat("hotbar.any", [this] { return inventory_.size() > 0 ? 1.0f : 0.0f; });
                hud.setFloat("hotbar.creative", [] { return 0.0f; });   // a shipped RPG has no Minecraft hotbar
                // BG3 ACTION BAR (CombatUiBg3 increment 4): one row per thing you can DO on
                // your turn - Attack, each spell (armed = ember, depleted = disabled), End Turn.
                // Clicks route through the "actionbar.use" handler with the row's record.
                // ── UNIFIED ACTION BAR (G-150) ───────────────────────────────────
                // TWELVE stored slots, not a list derived from whatever the player
                // happens to know. Empty slots are real and stay put, so the bar does not
                // change shape when a fight starts, and an arrangement the player made
                // survives a relaunch (PlayerProfile::actionBar).
                auto wrapInto = [](const std::string& text, size_t cols, std::string& out) {
                    size_t lineLen = 0;
                    for (size_t i = 0; i < text.size(); ) {
                        size_t j = text.find(' ', i);
                        if (j == std::string::npos) j = text.size();
                        const size_t wlen = j - i;
                        if (lineLen > 0 && lineLen + 1 + wlen > cols) { out += "\\n"; lineLen = 0; }
                        else if (lineLen > 0) { out += " "; lineLen += 1; }
                        out.append(text, i, wlen);
                        lineLen += wlen;
                        i = j + 1;
                    }
                };
                // One assignment -> the row that draws it. SHARED by the bar and the
                // spellbook, so a spell reads identically in both and the tooltip text
                // is written once.
                auto describe = [this, wrapInto](const Phyxel::Core::ActionSlot& sl,
                                                 Phyxel::UI::HudRecord& r) {
                    using K = Phyxel::Core::ActionSlot::Kind;
                    const bool myTurn = playerTurn_.isPlayerTurnActive();
                    const bool realTime = realTimePlayerCombat_.active();
                    const bool actionLeft = realTime ||
                        (myTurn && playerTurn_.budget() && playerTurn_.budget()->action);
                    const bool outOfCombat = !combatDirector_.inCombat();
                    r.floats["enabled"] = 0.0f;
                    r.floats["armed"] = 0.0f;
                    if (sl.empty()) return;
                    if (sl.kind == K::Action && sl.id == "attack") {
                        r.texts["label"] = "Attack";
                        r.texts["icon"] = "resources/ui/icons/spells/attack.png";
                        r.texts["tooltip"] = std::string("Attack\\nWeapon attack against the selected target.")
                                           + (actionLeft ? "" : "\\nUnavailable: no action left this turn");
                        r.floats["enabled"] = actionLeft ? 1.0f : 0.0f;
                        return;
                    }
                    if (sl.kind == K::Action && sl.id == "end_turn") {
                        r.texts["label"] = "End Turn";
                        r.texts["icon"] = "resources/ui/icons/spells/end_turn.png";
                        r.texts["tooltip"] = std::string("End Turn\\nPass the turn to the next combatant.")
                                           + (myTurn ? "" : "\\nUnavailable: it is not your turn");
                        r.floats["enabled"] = myTurn ? 1.0f : 0.0f;
                        return;
                    }
                    if (sl.kind == K::Spell) {
                        const std::string& sid = sl.id;
                        const auto* sd = Phyxel::Core::SpellRegistry::instance().getSpell(sid);
                        const std::string why = playerTurn_.castBlockedReason(sid);
                        const bool depleted = (why == "no slots" || why == "not prepared");
                        std::string label = sd ? sd->name : sid;
                        if (sd && !sd->isCantrip()) {
                            const int lvl = sd->level;
                            const int left = (lvl >= 1 && lvl <= Phyxel::Core::SpellSlots::MAX_SPELL_LEVEL)
                                                 ? playerCaster_.slots().remaining[lvl - 1] : 0;
                            label += " (" + std::to_string(left) + ")";
                        }
                        r.texts["label"] = label;
                        // Icons are generated from resources/spells/*.json by
                        // tools/gen_spell_icons.py; a spell with no PNG falls back to
                        // drawing its label rather than an empty square.
                        r.texts["icon"] = "resources/ui/icons/spells/" + sid + ".png";
                        std::string tip = label;
                        if (sd) {
                            tip += "\\n";
                            tip += sd->isCantrip() ? std::string("Cantrip")
                                                   : ("Level " + std::to_string(sd->level));
                            tip += std::string(" - ") + Phyxel::Core::spellSchoolName(sd->school);
                            if (sd->isSelf)               tip += " - Self";
                            else if (sd->isTouch)         tip += " - Touch";
                            else if (sd->rangeInFeet > 0) tip += " - " + std::to_string(sd->rangeInFeet) + " ft";
                            if (sd->hasDamage())
                                tip += "\\n" + sd->baseDamage.toString() + " "
                                     + Phyxel::Core::damageTypeToString(sd->damageType);
                            if (sd->hasHeal()) tip += "\\nHeals " + sd->healDice.toString();
                            if (sd->requiresConcentration) tip += "\\nConcentration";
                            if (!sd->description.empty()) { tip += "\\n"; wrapInto(sd->description, 38, tip); }
                        }
                        const bool rowEnabled = ((outOfCombat || actionLeft) && !depleted);
                        if (!rowEnabled && !why.empty()) tip += "\\nUnavailable: " + why;
                        r.texts["tooltip"] = tip;
                        r.floats["enabled"] = rowEnabled ? 1.0f : 0.0f;
                        r.floats["armed"] = (armedSpell_ == sid) ? 1.0f : 0.0f;
                        return;
                    }
                    // An ITEM can be assigned, dragged and saved, but nothing can fire it
                    // yet - this game has no use-item path at all. Say so in the tooltip
                    // rather than shipping a slot that silently does nothing.
                    r.texts["label"] = sl.id;
                    r.texts["icon"] = "resources/ui/icons/items/" + sl.id + ".png";
                    r.texts["tooltip"] = sl.id + "\\nItem\\nUnavailable: items cannot be used from the bar yet";
                };
                // The keybind label for each slot: 1-9, then 0, -, = (the WoW row).
                auto slotKeyLabel = [](int i) -> std::string {
                    if (i >= 0 && i <= 8) return std::string(1, static_cast<char>('1' + i));
                    if (i == 9)  return "0";
                    if (i == 10) return "-";
                    if (i == 11) return "=";
                    return "";
                };
                hud.setList("actionbar", [this, describe, slotKeyLabel]() {
                    std::vector<Phyxel::UI::HudRecord> rows;
                    const auto& bar = playerProfile_.actionBar;
                    for (int i = 0; i < Phyxel::Core::ActionBar::SLOT_COUNT; ++i) {
                        const auto& sl = bar.at(i);
                        Phyxel::UI::HudRecord r;
                        r.floats["slot"] = static_cast<float>(i);
                        describe(sl, r);
                        // Only a FILLED slot can be picked up; an empty one is a drop
                        // target and nothing else.
                        if (!sl.empty()) r.texts["payload"] = "slot:" + std::to_string(i);
                        const std::string key = slotKeyLabel(i);
                        if (!sl.empty() && !key.empty()) {
                            r.texts["tooltip"] = "[" + key + "] " + r.texts["tooltip"];
                        } else if (sl.empty()) {
                            r.texts["tooltip"] = "[" + key + "] Empty slot\\nDrag an ability here from the "
                                                 "abilities panel (P).";
                        }
                        rows.push_back(std::move(r));
                    }
                    return rows;
                });
                // Everything that CAN go on the bar: the two built-in actions plus every
                // spell the player knows. Dragging from here copies - this is a
                // catalogue, not an inventory - which is also how an action dragged off
                // the bar can be put back.
                hud.setFloat("spellbook.visible", [this] { return spellbookOpen_ ? 1.0f : 0.0f; });
                // Mouse close / toggle for a project's own Abilities layout (EndarSpire2 2026-12-31).
                hud.setAction("spellbook.close", [this](const Phyxel::UI::HudRecord&) { spellbookOpen_ = false; });
                hud.setAction("spellbook.toggle", [this](const Phyxel::UI::HudRecord&) {
                    spellbookOpen_ = !spellbookOpen_;
                });
                hud.setAction("spellbook.open", [this](const Phyxel::UI::HudRecord&) { spellbookOpen_ = true; });
                // Buttons that open the built-in screens the keys open (EndarSpire2 2027-01-02: a menu bar of
                // buttons), obeying the same rules: not over a conversation, inventory not over an open container.
                {
                    auto inDialogue = [this] { return dialogueSystem_ && dialogueSystem_->isActive(); };
                    auto inventory = [this, inDialogue](bool toggle) {
                        const auto s = screen_.getState();
                        if (inDialogue() || lootContainers_.activeContainer()) return;
                        if (s == Phyxel::UI::ScreenState::Playing || (toggle && s == Phyxel::UI::ScreenState::Inventory)) {
                            screen_.toggleInventory();
                            if (engine_) updateCursorMode(*engine_);
                        }
                    };
                    hud.setAction("inventory.toggle", [inventory](const Phyxel::UI::HudRecord&) { inventory(true); });
                    hud.setAction("inventory.open", [inventory](const Phyxel::UI::HudRecord&) { inventory(false); });
                    auto equipment = [this, inDialogue](bool toggle) {
                        if (inDialogue()) return;
                        if (equipScreen_.isOpen()) {
                            if (!toggle) return;
                            if (auto h = renderCoordinator_->hudData().resolveAction("equipment.close"))
                                (*h)(Phyxel::UI::HudRecord{});
                        } else if (screen_.getState() == Phyxel::UI::ScreenState::Playing) {
                            triggers_.executeHostAction(nlohmann::json{{"type", "show_equipment"}, {"character", "player"}}, "hud");
                        }
                        if (engine_) updateCursorMode(*engine_);
                    };
                    hud.setAction("equipment.toggle", [equipment](const Phyxel::UI::HudRecord&) { equipment(true); });
                    hud.setAction("equipment.open", [equipment](const Phyxel::UI::HudRecord&) { equipment(false); });
                    auto journal = [this, inDialogue](bool toggle) {
                        if (inDialogue()) return;
                        setJournalOpen(toggle ? !journalOpen() : true);
                    };
                    hud.setAction("journal.toggle", [journal](const Phyxel::UI::HudRecord&) { journal(true); });
                    hud.setAction("journal.open", [journal](const Phyxel::UI::HudRecord&) { journal(false); });
                    auto pause = [this](bool toggle) {
                        const auto s = screen_.getState();
                        if (s == Phyxel::UI::ScreenState::Playing ||
                            (toggle && s == Phyxel::UI::ScreenState::Paused)) {
                            screen_.togglePause();
                            if (engine_) updateCursorMode(*engine_);
                        }
                    };
                    hud.setAction("pause.toggle", [pause](const Phyxel::UI::HudRecord&) { pause(true); });
                    hud.setAction("pause.open", [pause](const Phyxel::UI::HudRecord&) { pause(false); });
                }
                hud.setList("spellbook", [this, describe]() {
                    std::vector<Phyxel::UI::HudRecord> rows;
                    using K = Phyxel::Core::ActionSlot::Kind;
                    auto add = [&](K kind, const std::string& id) {
                        Phyxel::UI::HudRecord r;
                        describe(Phyxel::Core::ActionSlot{kind, id}, r);
                        r.texts["payload"] = std::string(Phyxel::Core::ActionSlot::kindName(kind)) + ":" + id;
                        // The catalogue shows what a thing IS, never whether you can use
                        // it this instant - it is not the bar.
                        r.floats["enabled"] = 1.0f;
                        rows.push_back(std::move(r));
                    };
                    add(K::Action, "attack");
                    for (const auto& sid : playerSpells_) add(K::Spell, sid);
                    add(K::Action, "end_turn");
                    return rows;
                });
                // World-container screen on the UISystem (shared with the editor). Close also leaves the
                // Inventory screen state the container opened, and hands the cursor back to the game.
                Phyxel::UI::registerLootContainerHud(hud, &lootContainers_, &inventory_);
                // The player inventory screen on the UISystem (no ImGui); open in the Inventory state
                // when no container is, Close returns to play.
                Phyxel::UI::registerInventoryHud(hud, &inventory_,
                    [this] {{ return screen_.getState() == Phyxel::UI::ScreenState::Inventory &&
                                     !lootContainers_.activeContainer() && !equipScreen_.isOpen(); }},
                    [this] {{ screen_.resume(); if (engine_) updateCursorMode(*engine_); }});
                {
                    // The equipment screen (core/EquipmentScreen.h), shared with the editor; opened by show_equipment.
                    Phyxel::UI::EquipmentHudHost eh;
                    eh.screen = &equipScreen_;
                    eh.inventory = &inventory_;
                    eh.stats = [this] {
                        std::vector<std::vector<std::string>> rows;
                        auto f = [](float v) { char b[32]; std::snprintf(b, sizeof(b), "%g", v); return std::string(b); };
                        if (equipScreen_.target().id == "player")
                            if (auto* hc = playerCharacter_ ? playerCharacter_->getHealthComponent() : nullptr) {
                                rows.push_back({"health", "Health", f(hc->getHealth())});
                                rows.push_back({"max_health", "Max health", f(hc->getMaxHealth())});
                            }
                        float dmg = 0.0f, reach = 0.0f;
                        for (auto s : {Phyxel::Core::EquipSlot::MainHand, Phyxel::Core::EquipSlot::OffHand})
                            if (const auto* d = Phyxel::Core::ItemRegistry::instance().getItem(equipScreen_.itemIn(s))) {
                                dmg += d->damage; reach = std::max(reach, d->reach);
                            }
                        rows.push_back({"damage", "Damage", f(dmg)});
                        rows.push_back({"reach", "Reach", f(reach)});
                        return rows;
                    };
                    eh.emit = [this](const std::string& e, const nlohmann::json& d) {
                        LOG_INFO("Game", "{}: {}", e, d.dump());
                        triggers_.onEvent(e, d);
                    };
                    eh.onClosed = [this] { screen_.resume(); if (engine_) updateCursorMode(*engine_); };
                    eh.hideUnusable = [this] { return settings_.hideUnusableEquipment; };
                    Phyxel::UI::registerEquipmentHud(hud, std::move(eh));
                }
                {
                    // setting.<key>: the player's options as HUD values ("visibleWhen": "setting.show_minimap").
                    auto sa = std::make_shared<Phyxel::UI::MenuActions>();
                    fillSettingsActions(*sa);
                    hud.setPrefix("setting.",
                        [sa](const std::string& k) -> std::optional<float> {
                            if (!sa->onGetSetting) return std::nullopt;
                            return sa->onGetSetting(k);
                        },
                        [sa](const std::string& k) -> std::optional<std::string> {
                            if (!sa->onGetSetting) return std::nullopt;
                            char b[32]; std::snprintf(b, sizeof(b), "%g", sa->onGetSetting(k));
                            return std::string(b);
                        });
                }
                Phyxel::UI::registerSubtitleHud(hud, &subtitles_);
                Phyxel::UI::registerVideoHud(hud, &video_, renderCoordinator_ && renderCoordinator_->getUISystem()
                                                                ? renderCoordinator_->getUISystem()->getRenderer() : nullptr);
                Phyxel::UI::registerCharacterPreviewHud(hud, renderCoordinator_ && renderCoordinator_->getUISystem()
                                                                ? renderCoordinator_->getUISystem()->getRenderer() : nullptr);
                Phyxel::UI::setCharacterPreviewSourceResolver(
                    [this](const std::string& id) -> std::optional<Phyxel::UI::PreviewSource> {{
                        Phyxel::Scene::AnimatedVoxelCharacter* c = nullptr;
                        if (id == "player") c = playerCharacter_;
                        else if (entityRegistry_) {{
                            Phyxel::Scene::Entity* e = entityRegistry_->getEntity(id);
                            if (!e && id.rfind("npc_", 0) != 0) e = entityRegistry_->getEntity("npc_" + id);
                            c = dynamic_cast<Phyxel::Scene::AnimatedVoxelCharacter*>(e);
                            if (!c) if (auto* npc = dynamic_cast<Phyxel::Scene::NPCEntity*>(e)) c = npc->getAnimatedCharacter();
                        }}
                        if (!c) return std::nullopt;
                        return Phyxel::UI::previewSourceFor(*c, kinematicVoxelManager_.get());
                    }});
                hud.setAction("loot.button", [this](const Phyxel::UI::HudRecord& r) {
                    auto it = r.texts.find("action");
                    const std::string action = it == r.texts.end() ? std::string() : it->second;
                    if (action == "take_all") {
                        lootContainers_.transferAllToPlayer(lootContainers_.activeContainerId(), inventory_);
                        savePlayerProfile();
                        // Emptied: the container closed itself. Back to play - unless its event already opened
                        // another screen (party select, a tutorial), which then returns to play when it closes.
                        if (!lootContainers_.activeContainer() &&
                            screen_.getState() == Phyxel::UI::ScreenState::Inventory) screen_.resume();
                    } else if (action == "close") {
                        lootContainers_.closeActive();
                        screen_.resume();
                        if (engine_) updateCursorMode(*engine_);
                    }
                });
                hud.setAction("actionbar.drop", [this](const Phyxel::UI::HudRecord& r) {
                    onActionBarDrop(r);
                });
                hud.setAction("actionbar.use", [this](const Phyxel::UI::HudRecord& r) {
                    const auto it = r.floats.find("slot");
                    if (it != r.floats.end()) fireActionSlot(static_cast<int>(it->second));
                });
                hud.setList("hotbar", [this]() {
                    std::vector<Phyxel::UI::HudRecord> rows;
                    int n = std::min(inventory_.size(), 9);
                    int sel = inventory_.getSelectedSlot();
                    for (int i = 0; i < n; ++i) {
                        Phyxel::UI::HudRecord r;
                        auto slot = inventory_.getSlot(i);
                        if (slot && !slot->itemId.empty()) {
                            std::string lower;
                            lower.reserve(slot->itemId.size());
                            for (char c : slot->itemId) lower += static_cast<char>(std::tolower((unsigned char)c));
                            r.texts["icon"] = "resources/textures/source/" + lower + "_top.png";
                            r.texts["count"] = (slot->count > 1) ? std::to_string(slot->count) : std::string();
                        } else {
                            r.texts["icon"] = "";
                            r.texts["count"] = "";
                        }
                        r.floats["selected"] = (i == sel) ? 1.0f : 0.0f;
                        rows.push_back(std::move(r));
                    }
                    return rows;
                });

                // Timer-trigger countdown -> hud_countdown panel (replaces ImGui
                // renderCountdownHud). Shows the first active countdown's label + time.
                hud.setFloat("countdown.active", [this]() {
                    return triggers_.getActiveCountdowns().empty() ? 0.0f : 1.0f;
                });
                hud.setText("countdown.text", [this]() -> std::string {
                    auto cds = triggers_.getActiveCountdowns();
                    if (cds.empty()) return std::string();
                    const auto& c = cds.front();
                    int mins = static_cast<int>(c.remaining / 60.0f);
                    float secs = c.remaining - static_cast<float>(mins) * 60.0f;
                    char buf[160];
                    if (!c.label.empty()) snprintf(buf, sizeof(buf), "%s  %d:%04.1f", c.label.c_str(), mins, secs);
                    else                  snprintf(buf, sizeof(buf), "%d:%04.1f", mins, secs);
                    return std::string(buf);
                });""" + dialogue_providers + """
            }"""

    return textwrap.dedent(f"""\
        #include "{class_name}.h"
        #include "core/ChunkManager.h"
        #include "core/GameDefinitionLoader.h"
        #include "core/SceneManager.h"
        #include "graphics/Camera.h"
        #include "graphics/CameraManager.h"
        #include "graphics/RenderCoordinator.h"
        #include "input/InputManager.h"
        #include "physics/PhysicsWorld.h"
        #include "scene/AnimatedVoxelCharacter.h"
        #include "vulkan/VulkanDevice.h"
        #include "vulkan/RenderPipeline.h"
        #include "ui/WindowManager.h"
        #include "ui/ImGuiRenderer.h"
        #include "ui/GameScreen.h"
        #include "core/ChunkStreamingManager.h"
        #include "core/WorldStorage.h"
        #include "core/InteractionManager.h"
        #include "core/AudioSystem.h"
        #include "utils/PerformanceProfiler.h"
        #include "utils/PerformanceMonitor.h"
        #include "utils/Logger.h"
        #include <nlohmann/json.hpp>
        #include <glm/glm.hpp>
        #include <GLFW/glfw3.h>
        #include <fstream>
        #include <filesystem>
        #include <algorithm>
        #include <functional>
        #include "graphics/AnimationSystem.h"   // prewarm (G-181)
        #include <cctype>
        #include <optional>
        #include <variant>

        // ====================================================================
        // Entity Spawning
        // ====================================================================

        Phyxel::Scene::Entity* {class_name}::spawnEntity(
                const std::string& type, const glm::vec3& pos, const std::string& animFile) {{
            if (type == "animated") {{
                auto ptr = std::make_unique<Phyxel::Scene::AnimatedVoxelCharacter>(
                    engine_->getPhysicsWorld(), pos);
                auto* raw = ptr.get();
                std::string file = animFile.empty() ? "resources/animated_characters/humanoid.anim" : animFile;
                if (raw->loadModel(file)) {{
                    raw->playAnimation("idle");
                }} else {{
                    LOG_ERROR("{class_name}", "Failed to load animated character: {{}}", file);
                }}
                entities_.push_back(std::move(ptr));
                return raw;
            }} else if (type == "physics" || type == "spider") {{
                // The Bullet-era PhysicsCharacter/SpiderCharacter are deprecated and no
                // longer ship with the engine — fall back to the animated character.
                LOG_WARN("{class_name}", "Entity type '{{}}' is deprecated; spawning 'animated' instead", type);
                return spawnEntity("animated", pos, animFile);
            }}
            LOG_WARN("{class_name}", "Unknown entity type: {{}}", type);
            return nullptr;
        }}

        // ====================================================================
        // Cursor mode helper
        // ====================================================================

        void {class_name}::updateCursorMode(Phyxel::Core::EngineRuntime& engine) {{
            auto* window = engine.getWindowManager();
            if (!window) return;
            // Test-API mode (--test): an automated harness drives the game — no
            // human is at the window. NEVER grab the OS cursor: a background
            // test run must not capture the user's mouse, and a hard-killed
            // process whose window held a GLFW_CURSOR_DISABLED grab can leave
            // the cursor locked/confined until the desktop refocuses.
            // (config.testApiEnabled is set in main() BEFORE init, unlike
            // testApiRunning(), which only turns true on the first onUpdate.)
            if (engine.getConfig().testApiEnabled) {{
                window->setCursorVisible(true);
                return;
            }}
            bool inDialogue = dialogueSystem_ && dialogueSystem_->isActive();
            // A menu scene always wants a free cursor (its buttons are clickable);
            // so does turn-based combat (BG3-style click-targeting under the
            // tactical camera).
            bool shouldCapture = !menuSceneActive_ && !pointerMode_ &&
                                 !(renderCoordinator_ && renderCoordinator_->hudData().anyPanelOpen()) &&
                                 !Phyxel::UI::isMouseFree(screen_.getState()) && !inDialogue &&
                                 !combatDirector_.inCombat();
            // Pointer-driven games: the cursor is free, and disappears only while a
            // mouse-button DRAG turns the view (WoW hides it for the drag and puts it
            // back where it was — GLFW restores the position on re-enable).
            window->setCursorVisible(!shouldCapture && !(pointerMode_ && pointerDragging_));
        }}

        // ====================================================================
        // Initialization
        // ====================================================================

        bool {class_name}::onInitialize(Phyxel::Core::EngineRuntime& engine) {{
            LOG_INFO("{class_name}", "Initializing...");
            engine_ = &engine;

            // Create game subsystems
            entityRegistry_ = std::make_unique<Phyxel::Core::EntityRegistry>();
            npcManager_ = std::make_unique<Phyxel::Core::NPCManager>();
            npcManager_->setPhysicsWorld(engine.getPhysicsWorld());
            npcManager_->setChunkManager(engine.getChunkManager());  // NavGrid needs a chunk source (pathfinding + test-API reachability)
            npcManager_->setEntityRegistry(entityRegistry_.get());

            // ── VISIBLE WEAPONS ────────────────────────────────────────────
            // An NPC's game.json "weapon" only ever set a damage/animation
            // profile string: soldiers fought a whole battle bare-handed while
            // the axes and swords existed as assets nobody attached. The engine
            // has the grip metadata (ItemDefinition::held: bone, offset, euler,
            // scale) and the character can resolve the bone, but the wire
            // between them lived ONLY in the editor — another standalone parity
            // gap. This is that wire, ported.
            // Its own template manager: a generated game has none, and the
            // weapon models must come from somewhere. Templates load on demand
            // (one .voxel per distinct weapon) rather than scanning the whole
            // library at boot.
            // (One argument since DebrisInteractionPlan 1d deleted DynamicObjectManager; the
            // scaffold kept passing nullptr for it and every scaffolded game failed to build.)
            weaponTemplates_ = std::make_unique<Phyxel::ObjectTemplateManager>(engine.getChunkManager());
            // The full template library + a placed-object registry: without them the
            // GameDefinitionLoader silently skipped every game.json template, item prop
            // and transition marker in a SHIPPED build (Ravenmere G-65 / G-87 root - the
            // editor had them, the standalone never did).
            templates_ = std::make_unique<Phyxel::ObjectTemplateManager>(engine.getChunkManager());
            templates_->loadTemplates("resources/templates");
            placedObjects_ = std::make_unique<Phyxel::Core::PlacedObjectManager>(
                engine.getChunkManager(), templates_.get(), nullptr);
            kinematicVoxelManager_ = std::make_unique<Phyxel::Core::KinematicVoxelManager>();
            // Decals refuse a quad buried in solid geometry (the same read as the editor).
            Phyxel::Core::setDecalSolidQuery([this](const glm::vec3& p) {{
                auto* cm = engine_ ? engine_->getChunkManager() : nullptr;
                const auto* reads = cm ? cm->voxFoundReads() : nullptr;
                return reads && reads->voxel(glm::ivec3(glm::floor(p * 8.0f))) != 0;
            }});
            kinematicVoxelManager_->setPhysicsWorld(engine.getPhysicsWorld());
            // Pickup item props (game.json "pickups", the spawn_item action): static until picked up.
            itemProps_ = std::make_unique<Phyxel::Core::ItemPropManager>();
            itemProps_->setDependencies(placedObjects_.get(), templates_.get(), kinematicVoxelManager_.get(),
                                        engine.getChunkManager());
            doorManager_ = std::make_unique<Phyxel::Core::DoorManager>();
            doorManager_->setEventSink([this](const std::string& event, const nlohmann::json& data) {{
                triggers_.onEvent(event, data);   // door_locked / door_unlocked
            }});
            doorManager_->setKinematicVoxelManager(kinematicVoxelManager_.get());
            doorManager_->setPlacedObjectManager(placedObjects_.get());
            doorManager_->setObjectTemplateManager(templates_.get());
            // Dynamic doors are not chunk voxels. Feed their exact current leaf
            // bounds into the NavGraph obstacle overlay, then incrementally
            // refresh that overlay at settle. Closed doors are planner barriers;
            // fully-open doors disappear from navigation without a full rebuild.
            npcManager_->setNavObstacleProvider([this]() {{
                return doorManager_
                    ? doorManager_->navObstacleBoxes()
                    : std::vector<std::pair<glm::vec3, glm::vec3>>{{}};
            }});
            npcManager_->setDoorTraversalRequest([this](const glm::vec3& from,
                                                         const glm::vec3& to) {{
                return doorManager_ && doorManager_->requestTraversal(from, to);
            }});
            doorManager_->setSettleCallback([this](const std::string&, bool) {{
                if (npcManager_) npcManager_->refreshNavObstacles();
            }});
            // NOTE: the render hookup CANNOT happen here — renderCoordinator_ is
            // not constructed until later in this function. Doing it here left
            // `if (renderCoordinator_)` false, the call never ran, and weapons
            // attached correctly to hands and were simply never drawn. See the
            // hookup after the RenderCoordinator is created.
            // items.json was loaded only by the editor, so a shipped game had an
            // EMPTY item registry and every weapon lookup missed silently.
            const int loadedItems =
                Phyxel::Core::ItemRegistry::instance().loadFromFile("resources/items.json");
            if (loadedItems <= 0)
                LOG_WARN("{class_name}", "items.json loaded {{}} items - NPC weapons will be invisible",
                         loadedItems);
            else
                LOG_INFO("{class_name}", "item registry: {{}} items", loadedItems);
            registerBehaviorActions();
            installDoctrine();
            // Real-time casters (RangedCasterBehavior) route their spells
            // through the SAME cast visual + damage funnel as everyone else.
            // Without this they fall back to raw takeDamage: no VFX, no death
            // events, no logs — a 20v20 where combatants died of nothing.
            npcManager_->setCasterCastHook(
                [this](const std::string& casterId, const std::string& spellId,
                       const std::string& targetId, const glm::vec3& targetPos, float damage) {{
                    auto* target = entityRegistry_ ? entityRegistry_->getEntity(targetId) : nullptr;
                    playCastVisualFor(characterOf(casterId), spellId, targetPos,
                        [this, target, targetId, casterId, damage]() {{
                            if (!target) return;
                            if (combatSystem_)
                                combatSystem_->applyDamage(target, targetId, damage, casterId,
                                                           Phyxel::Core::DamageType::Fire);
                            else if (auto* hc = target->getHealthComponent())
                                hc->takeDamage(damage);
                        }});
                }});

            dialogueSystem_ = std::make_unique<Phyxel::UI::DialogueSystem>();
            speechBubbleManager_ = std::make_unique<Phyxel::UI::SpeechBubbleManager>();
            speechBubbleManager_->setEntityRegistry(entityRegistry_.get());
            npcManager_->setSpeechBubbleManager(speechBubbleManager_.get());

            storyEngine_ = std::make_unique<Phyxel::Story::StoryEngine>();

            // Declarative dialogue hooks: node-reach events feed triggers, node
            // actions share the trigger "then" vocabulary, choice conditions
            // read story variables. (See docs/GameCreationGuide.md.)
            Phyxel::Core::HostActions::wireDialogueAudio(*dialogueSystem_, engine_->getAudioSystem());
            dialogueSystem_->setEventSink([this](const std::string& type, const nlohmann::json& data) {{
                triggers_.onEvent(type, data);
            }});
            dialogueSystem_->setActionExecutor([this](const nlohmann::json& a) {{
                triggers_.executeHostAction(a, "dialogue");
            }});
            dialogueSystem_->setVariableResolver(
                [this](const std::string& name) -> std::optional<nlohmann::json> {{
                    if (!storyEngine_) return std::nullopt;
                    const auto* var = storyEngine_->getWorldState().getVariable(name);
                    if (!var) return std::nullopt;
                    return std::visit([](const auto& v) {{ return nlohmann::json(v); }}, var->value);
                }});
            // Skill-check choices ("skillCheck": {{"skill":"Persuasion","dc":15}}) roll
            // against the PLAYER's sheet: skill bonus (proficiency-aware) or raw ability
            // modifier. Reputation gates have no faction ledger in the shell yet -> 0.
            // (Ravenmere gap G-03: DialogueSkillCheck existed but nothing wired it.)
            // Choice costs ("cost") + item conditions read the player's inventory (editor parity).
            dialogueSystem_->setInventoryHooks(
                [this](const std::string& item) {{ return inventory_.countItem(item); }},
                [this](const std::string& item, int n) {{
                    if (inventory_.countItem(item) < n) return false;
                    return inventory_.removeItem(item, n) == n;
                }});
            dialogueSystem_->setSkillBonusResolver([this](const Phyxel::Core::DialogueSkillCheck& c) -> int {{
                switch (c.type) {{
                    case Phyxel::Core::DialogueCheckType::SkillCheck:   return playerSheet_.skillBonus(c.skill);
                    case Phyxel::Core::DialogueCheckType::AbilityCheck: return playerSheet_.attributes.modifier(c.ability);
                    case Phyxel::Core::DialogueCheckType::ReputationGate: return 0;
                }}
                return 0;
            }});

            // Interaction manager — detects player proximity to NPCs, handles E-key
            interactionManager_ = std::make_unique<Phyxel::Core::InteractionManager>();
            interactionManager_->setEntityRegistry(entityRegistry_.get());
            interactionManager_->setPlacedObjectManager(placedObjects_.get());
            // A removed NPC (a reload, a scene change) leaves no dangling prompt target behind.
            if (npcManager_) npcManager_->setOnNpcRemoved([this](Phyxel::Scene::NPCEntity* npc) {{
                if (interactionManager_) interactionManager_->forgetNPC(npc);
            }});
            interactionHandlers_.registerHandler("npc",
                std::make_unique<Phyxel::Core::NPCInteractionHandler>(entityRegistry_.get()));
            interactionHandlers_.registerHandler("door_handle",
                std::make_unique<Phyxel::Core::DoorInteractionHandler>(doorManager_.get(),
                    [this](const std::string& itemId) {{ return inventory_.hasItem(itemId); }}));
            auto lootHandler = std::make_unique<Phyxel::Core::LootContainerInteractionHandler>(
                &lootContainers_, &inventory_);
            lootHandler->setResultCallback([this](const std::string& objectId,
                    Phyxel::Core::LootContainerInteractionResult result) {{
                if (result == Phyxel::Core::LootContainerInteractionResult::Opened) {{
                    screen_.setState(Phyxel::UI::ScreenState::Inventory);
                    if (engine_) updateCursorMode(*engine_);
                }} else if (result == Phyxel::Core::LootContainerInteractionResult::Locked) {{
                    LOG_INFO("{class_name}", "Loot container '{{}}' is locked", objectId);
                }}
            }});
            interactionHandlers_.registerHandler("loot_container", std::move(lootHandler));
            // game.json "fixtures": a use runs its actions through the trigger vocabulary (editor parity).
            interactionHandlers_.registerHandler("fixture",
                std::make_unique<Phyxel::Core::FixtureInteractionHandler>(&worldFixtures_));
            {{
                // [E] on a pickup item prop: into the inventory (editor parity, Application's pickup handler).
                auto pickupHandler = std::make_unique<Phyxel::Core::PickupInteractionHandler>();
                pickupHandler->setPickupCallback([this](const std::string& objectId) {{
                    if (!itemProps_) return;
                    glm::vec3 at(0.0f);
                    if (const auto* prop = itemProps_->get(objectId)) at = glm::vec3(prop->lastTransform[3]);
                    std::string instanceUuid;
                    const std::string itemId = itemProps_->pickupProp(objectId, &instanceUuid);
                    if (itemId.empty()) return;
                    bool full;
                    if (!instanceUuid.empty()) {{
                        Phyxel::Core::ItemStack st;
                        st.itemId = itemId;
                        st.instanceUuid = instanceUuid;
                        if (const auto* d = Phyxel::Core::ItemRegistry::instance().getItem(itemId)) st.maxStack = d->maxStack;
                        full = !inventory_.addItemStack(st);
                    }} else {{
                        full = inventory_.addItem(itemId, 1) > 0;
                    }}
                    if (full) {{   // inventory full: the prop goes back where it was
                        itemProps_->spawnProp(itemId, at, 0.0f, true, instanceUuid);
                        return;
                    }}
                    triggers_.onEvent("item_picked_up", {{{{"itemId", itemId}}, {{"objectId", objectId}}}});
                }});
                interactionHandlers_.registerHandler("pickup", std::move(pickupHandler));
            }}
            worldFixtures_.setActionRunner([this](const nlohmann::json& a, const std::string& src) {{
                triggers_.executeHostAction(a, src);
            }});
            worldFixtures_.setEventSink([this](const std::string& event, const nlohmann::json& data) {{
                triggers_.onEvent(event, data);
            }});
            worldFixtures_.setVariableResolver(
                [this](const std::string& name) -> std::optional<nlohmann::json> {{
                    if (!storyEngine_) return std::nullopt;
                    const auto* var = storyEngine_->getWorldState().getVariable(name);
                    if (!var) return std::nullopt;
                    return std::visit([](const auto& v) {{ return nlohmann::json(v); }}, var->value);
                }});
            lootContainers_.setEventSink([this](const std::string& event,
                                                 const nlohmann::json& data) {{
                triggers_.onEvent(event, data);
                const std::string sound = data.value("sound", std::string());
                if (!sound.empty())
                    if (auto* registry = engine_ ? engine_->getSoundRegistry() : nullptr)
                        registry->playEvent(sound);
            }});
            interactionManager_->setHandlerRegistry(&interactionHandlers_);
            // KES-F15: reject candidates hidden behind world geometry. Stop
            // before the endpoint so an interaction point on a solid door or
            // prop does not occlude itself.
            if (auto* interactionWorld = engine.getChunkManager()) {{
                interactionManager_->setOcclusionTest(
                    [interactionWorld](const glm::vec3& from, const glm::vec3& to) {{
                        const glm::vec3 delta = to - from;
                        const float length = glm::length(delta);
                        if (length < 0.5f) return false;
                        const glm::vec3 direction = delta / length;
                        // Imported and authored props can occupy only a fine
                        // fraction of a one-metre cube.  Coarse hasVoxelAt()
                        // made an external latch look occluded whenever it
                        // shared that cube with the visible container body.
                        // Sample the switched world's 1/9 m occupancy instead.
                        constexpr float kMicroStep = 1.0f / 18.0f;
                        for (float distance = kMicroStep;
                             distance < length - kMicroStep;
                             distance += kMicroStep) {{
                            const glm::vec3 sample = from + direction * distance;
                            if (interactionWorld->occupiedMicro(
                                    glm::ivec3(glm::floor(sample * 9.0f))))
                                return true;
                        }}
                        return false;
                    }});
            }}

            // Load user settings (AI config, display prefs, etc.)
            Phyxel::Core::GameSettings::loadFromFile("settings.json", settings_);

            // Push keybindings into the InputManager action map (single source of
            // truth for action->key, so rebinds take effect at runtime). The
            // InputManager already seeds engine defaults, so an empty list just
            // keeps those; a non-empty list (user rebinds) overrides per action.
            if (settings_.keybindings.empty())
                settings_.keybindings = Phyxel::Core::GameSettings::defaultKeybindings();
            if (auto* in = engine.getInputManager()) {{
                std::vector<std::pair<std::string, std::pair<int, int>>> saved;
                for (const auto& kb : settings_.keybindings) saved.push_back({{kb.action, {{kb.key, kb.modifiers}}}});
                in->applyKeybindings(saved);
                in->setInvertY(settings_.invertY);
            }}
            applyPlayerDisplaySettings();   // shadows / grass / swapped mouse buttons (EndarSpire2 2027-01-02)

            // Apply persisted volume settings to the engine's AudioSystem at boot.
            // Without this the sliders only mutate settings_ fields and the mixer
            // never hears about them (StandaloneParityGaps.md §1, AudioSystem row).
            applyAudioSettings();

            // AI conversation service — enables LLM-driven NPC dialogue
            aiConversationService_ = std::make_unique<Phyxel::AI::AIConversationService>(
                storyEngine_.get(), entityRegistry_.get(), dialogueSystem_.get());

            auto* worldStorage = engine.getChunkManager()->m_streamingManager.getWorldStorage();
            if (worldStorage) {{
                Phyxel::AI::LLMConfig llmConfig;
                llmConfig.provider = settings_.aiProvider;
                llmConfig.model    = settings_.aiModel;
                llmConfig.apiKey   = settings_.aiApiKey;
                if (aiConversationService_->initialize(worldStorage->getDb(), llmConfig)) {{
                    LOG_INFO("{class_name}", "AI Conversation Service ready (configured={{}})",
                             aiConversationService_->isConfigured() ? "yes" : "no");
                }}
            }}

            // World-space line pass (target rings, movement paths - CombatUiBg3 increment 3).
            // Only the editor used to create one; a shipped game had none, so every ring
            // queued by the shell went nowhere (probe L4 2026-09-11).
            raycastVisualizer_ = std::make_unique<Phyxel::RaycastVisualizer>();
            raycastVisualizer_->initialize(engine.getVulkanDevice());
            // Create the render coordinator
            renderCoordinator_ = std::make_unique<Phyxel::Graphics::RenderCoordinator>(
                engine.getVulkanDevice(),
                engine.getRenderPipeline(),
                engine.getDynamicRenderPipeline(),
                engine.getImGuiRenderer(),
                engine.getWindowManager(),
                engine.getInputManager(),
                engine.getCamera(),
                engine.getChunkManager(),
                engine.getPerformanceMonitor(),
                engine.getPerformanceProfiler(),
                raycastVisualizer_.get(), nullptr
            );
            applyPlayerDisplaySettings();   // again, now that the renderer exists (grass / foliage)
            // Deterministic emissive-circuit flicker may be gated by a story
            // variable. Keep this on the live world state so trigger actions
            // enable it without rebuilding or re-registering the light.
            renderCoordinator_->setEmissiveCircuitStoryResolver([this](const std::string& name) {{
                if (!storyEngine_) return false;
                const auto* var = storyEngine_->getWorldState().getVariable(name);
                if (!var) return false;
                const nlohmann::json value = std::visit(
                    [](const auto& v) {{ return nlohmann::json(v); }}, var->value);
                if (value.is_boolean()) return value.get<bool>();
                if (value.is_number()) return value.get<double>() != 0.0;
                if (value.is_string()) {{
                    const std::string text = value.get<std::string>();
                    return !text.empty() && text != "false" && text != "0";
                }}
                return false;
            }});
            renderCoordinator_->setNPCManager(npcManager_.get());
            // The player character lives in entities_, NOT the NPCManager. Without
            // this the RenderCoordinator's entities pointer stays null and
            // renderEntities()/renderInstancedCharacters() skip the player entirely
            // — the world renders as empty terrain with an invisible (but loaded +
            // camera-followed) body. (game-dev feedback round 5 — UIShowcase.)
            renderCoordinator_->setEntities(&entities_);
            // Held NPC weapons are kinematic voxel objects; without this the
            // renderer has no idea they exist. They still attach to grip bones
            // and track them correctly — telemetry showed weapon and owner
            // positions matching to within a unit — they are simply never drawn.
            // An earlier version of this hookup sat ~100 lines above, BEFORE the
            // RenderCoordinator was constructed, where `if (renderCoordinator_)`
            // was quietly false.
            if (kinematicVoxelManager_)
                renderCoordinator_->setKinematicVoxelManager(kinematicVoxelManager_.get());
            // Item effects (a torch's flame + light) and what NPCs hold - the same engine code
            // the editor runs. The shipped game had neither: NPC held items were a load-once,
            // combat-weapon-only copy with no effects, so no torch could burn in a hand.
            itemEffects_ = std::make_unique<Phyxel::Core::ItemEffectSystem>();
            renderCoordinator_->wireItemEffects(*itemEffects_);
            if (kinematicVoxelManager_ && weaponTemplates_) {{
                Phyxel::ObjectTemplateManager* tm = weaponTemplates_.get();
                auto resolveHeldTemplate = [tm](const Phyxel::Core::ItemDefinition& d)
                        -> const Phyxel::VoxelTemplate* {{
                    if (const auto* t = tm->getTemplate(d.id)) return t;
                    // items.json stores templateFile relative to resources/templates.
                    if (!tm->loadTemplate("resources/templates/" + d.templateFile, d.id))
                        tm->loadTemplate(d.templateFile, d.id);
                    return tm->getTemplate(d.id);
                }};
                npcHeldItems_ = std::make_unique<Phyxel::Core::NpcHeldItems>(
                    kinematicVoxelManager_.get(), resolveHeldTemplate, itemEffects_.get());
                playerHeldItem_ = std::make_unique<Phyxel::Core::CharacterHeldItem>(
                    "held_player", kinematicVoxelManager_.get(), resolveHeldTemplate,
                    itemEffects_.get());
            }}
            // Ranged NPC behavior is created while game.json loads below, so
            // install its host hook first. The hook resolves the live held
            // item's authored muzzle and launches through RangedWeaponSystem;
            // it never applies raw behavior damage.
            if (npcManager_) {{
                npcManager_->setRangedWeaponFireHook(
                    [this](const std::string& sourceId, const std::string& weaponId,
                           const std::string& targetId) {{
                        return fireRangedWeapon(sourceId, weaponId, targetId);
                    }});
                npcManager_->setRangedWeaponPoseHook(
                    [this](const std::string& sourceId, const std::string& weaponId,
                           const std::string& targetId, const std::string& semantic) {{
                        if (auto* character = characterOf(sourceId))
                            semanticAnimations_.apply(semantic, *character);
                        if (rangedWeapons_)
                            rangedWeapons_->recordCue(sourceId, targetId, weaponId, semantic);
                    }});
            }}
            // NPCs get the world clock and the light manager (the editor wires both; the shell
            // never did, so every schedule read noon and isNight=false in a shipped game).
            if (npcManager_) {{
                npcManager_->setDayNightCycle(&renderCoordinator_->getDayNightCycle());
                npcManager_->setLightManager(&renderCoordinator_->getLightManager());
            }}
{hud_setup}

            // {{{{token}}}} interpolation in menu labels: {{{{playtime}}}} shows the gameplay clock
            // (speedrun time on credits), {{{{story.<var>}}}} reads a StoryEngine world variable set by
            // triggers/dialogue. Set BEFORE loadGameDefinition(): a multi-scene game whose startScene is a
            // menu fires cb.onMenuSceneLoaded during the load, and its loadMenuInto takes this resolver.
            menuTokenResolver_ =
                [this](const std::string& token) -> std::optional<std::string> {{
                if (token.rfind("save.", 0) == 0)   // {{{{save.count}}}} / {{{{save.<n>.name}}}} (core/SaveSlots.h)
                    return Phyxel::Core::SaveSlots::token(Phyxel::Core::AssetManager::instance().projectDir(), token);
                if (token == "playtime") {{
                    const int mins = static_cast<int>(elapsed_ / 60.0f);
                    const float secs = elapsed_ - static_cast<float>(mins) * 60.0f;
                    char buf[32];
                    snprintf(buf, sizeof(buf), "%d:%04.1f", mins, secs);
                    return std::string(buf);
                }}
                if (token.rfind("story.", 0) == 0 && storyEngine_) {{
                    const auto* var = storyEngine_->getWorldState().getVariable(token.substr(6));
                    if (!var) return std::nullopt;
                    return std::visit([](const auto& v) -> std::string {{
                        using T = std::decay_t<decltype(v)>;
                        if constexpr (std::is_same_v<T, std::string>) return v;
                        else if constexpr (std::is_same_v<T, bool>)   return v ? "true" : "false";
                        else if constexpr (std::is_same_v<T, float>) {{
                            char b[32]; snprintf(b, sizeof(b), "%.2f", v); return std::string(b);
                        }}
                        else return std::to_string(v);
                    }}, var->value);
                }}
                return std::nullopt;
            }};

            // Load game definition (NPCs, story, camera — world is pre-baked in SQLite)
            if (!loadGameDefinition(engine)) {{
                LOG_WARN("{class_name}", "No game.json found — starting with empty world");
            }}
            // GPU debris: the same runtime the editor uses (solver, mover feeds, voxel breaks).
            // Off via game.json debris.enabled=false or --disable-gpu-debris; when off it logs
            // one ERROR and every break refuses its pieces (counted), never a silent half-state.
            initDebris(engine, renderCoordinator_.get(), debrisConfig_);

            // Wire NPC interaction callback — priority: AI conversation > tree dialogue
            interactionManager_->setInteractCallback([this](Phyxel::Scene::NPCEntity* npc) {{
                if (!dialogueSystem_ || !npc) return;
                // Speakers face each other for the conversation (the camera-coupled
                // player facing is suppressed while dialogue is active, so the snap
                // holds — see the updateGameplayCamera call).
                if (playerCharacter_) {{
                    faceToward(playerCharacter_, npc->getPosition());
                    if (auto* npcCh = npc->getAnimatedCharacter())
                        faceToward(npcCh, playerCharacter_->getPosition());
                }}
                auto* provider = npc->getDialogueProvider();

                // AI conversation via direct LLM
                if (provider && provider->isAIMode() &&
                    aiConversationService_ && aiConversationService_->isConfigured()) {{
                    std::string npcId = entityRegistry_ ? entityRegistry_->getEntityId(npc) : npc->getName();
                    if (aiConversationService_->startConversation(npc, npcId, npc->getName())) {{
                        LOG_INFO("{class_name}", "Started AI conversation with '{{}}'", npc->getName());
                        if (engine_) updateCursorMode(*engine_);
                        return;
                    }}
                }}

                // Fallback: tree-based dialogue
                const Phyxel::UI::DialogueTree* tree = provider ? provider->getDialogueTree() : nullptr;
                if (tree) {{
                    dialogueSystem_->startConversation(npc->getName(), tree);
                    if (engine_) updateCursorMode(*engine_);
                }} else {{
                    LOG_INFO("{class_name}", "NPC '{{}}' has no dialogue", npc->getName());
                }}
            }});

            // No "player" in the definition = no player character. (A default one used to be
            // dropped at (16, 25, 16) whatever the world held -- into an empty world it just fell,
            // playing the fall clip. Owner 2026-12-16: no character goes into a world unasked.)

            // Default to a third-person camera following the player — but only when
            // the game definition didn't author a camera "mode" itself (a maze
            // crawler authored as first_person must START first-person).
            if (playerCharacter_) {{
                auto* cam = engine.getCamera();
                if (!authoredCameraMode_) {{
                    cam->setMode(Phyxel::Graphics::CameraMode::ThirdPerson);
                }}
                cam->setDistanceFromTarget(4.0f);
            }}

            // Completing an objective (from any caller: trigger action, gameplay
            // code) feeds the "objective_complete" event back into the trigger
            // system, so quest chains compose declaratively:
            //   {{when: {{event: "objective_complete", id: "main_quest"}}, then: [...]}}
            // Mirrors the editor host's ObjectiveTracker wiring.
            objectiveTracker_.onCompleted = [this](const std::string& id) {{
                triggers_.onEvent("objective_complete", {{{{"id", id}}}});
                if (objectiveXp_ > 0) grantXP(objectiveXp_, id.c_str());
            }};

            // Turn-based combat stack — the same director/AI/player-turn wiring the
            // editor host has (docs/TurnBasedCombat.md; StandaloneParityGaps.md §1).
            // All of it no-ops until an encounter begins (start_combat trigger action
            // or POST /api/rpg/combat/start on the test API).
            combatSystem_ = std::make_unique<Phyxel::Core::CombatSystem>();
            // Combat audio: impacts/grunts/death screams at the target from
            // applyDamage, swings/battle cries from CombatBehavior — shipped
            // games sound like the editor (StandaloneParityGaps discipline).
            combatSystem_->setSoundRegistry(engine.getSoundRegistry());
            // W5: the player's weapon upgrades live on its inventory stack; everyone else's in combat.weaponUpgrades.
            combatSystem_->setSocketsProvider([this](const Phyxel::Scene::Entity* wielder, const std::string& itemId) {{
                if (wielder && wielder == playerCharacter_) return inventory_.socketsOf(itemId);
                return wielder ? wielder->combatTraits().weaponUpgrades : std::vector<std::string>{{}};
            }});
            combatSystem_->setInvulnerabilityQuery([](const Phyxel::Scene::Entity* e) -> bool {{
                if (const auto* a = dynamic_cast<const Phyxel::Scene::AnimatedVoxelCharacter*>(e))
                    return a->isDodgeInvulnerable();
                return false;
            }});
            // Damage reactions + DECLARATIVE death hooks. Every kill emits
            // "entity_died" {{id}} into the trigger system (gate quests on a
            // specific kill), and the encounter resolves itself: the dead
            // combatant leaves the initiative; when no enemy-side combatant
            // remains, combat ends and "combat_victory" fires (the player's
            // death fires "player_died" for game-over wiring instead).
            // On-hit conditions (docs/WeaponProperties.md W4) reach triggers as an event.
            combatSystem_->setOnCondition([this](const nlohmann::json& e) {{
                triggers_.onEvent("condition_applied", e);
            }});
            combatSystem_->setOnDamage([this](const Phyxel::Core::DamageEvent& ev) {{
                // Every hit on the player, so a death never arrives unexplained (editor parity, 2027-01-02).
                if (ev.targetId == "player" && ev.actualDamage > 0.0f)
                    triggers_.onEvent("player_damaged", {{{{"id", "player"}}, {{"amount", ev.actualDamage}},
                                                          {{"source", ev.attackerId}}, {{"killed", ev.killed}}}});
                if (!entityRegistry_) return;
                Phyxel::Scene::Entity* tgt = entityRegistry_->getEntity(ev.targetId);
                if (tgt) {{
                    Phyxel::Scene::AnimatedVoxelCharacter* hitChar = nullptr;
                    if (auto* npcE = dynamic_cast<Phyxel::Scene::NPCEntity*>(tgt)) hitChar = npcE->getAnimatedCharacter();
                    else hitChar = dynamic_cast<Phyxel::Scene::AnimatedVoxelCharacter*>(tgt);
                    if (hitChar) {{
                        if (ev.killed) hitChar->die();
                        else           hitChar->hitReact(ev.actualDamage >= 11.0f);
                    }}
                }}
                if (!ev.killed) {{
                    // A surviving defender snaps to face its attacker (hit react
                    // plays toward the threat, and the counter-attack lines up).
                    if (!ev.attackerId.empty())
                        if (auto* atk = characterOf(ev.attackerId))
                            faceToward(characterOf(ev.targetId), atk->getPosition());
                    return;
                }}
                // An officer's death costs his squad its orders — the engine
                // keeps the last one but stops issuing new ones, so a
                // decapitated squad fights on without coordination.
                command_.notifyDeath(ev.targetId);
                triggers_.onEvent("entity_died", {{{{"id", ev.targetId}}}});
                if (ev.targetId == "player") {{
                    // The player is DEAD. Until 2026-09-08 this only emitted an event
                    // nobody listened to: the encounter ran on with a corpse taking
                    // turns and the screen stayed "playing" (Ravenmere gap G-38).
                    // Now: the encounter ends, and unless game.json opts out with
                    // "lose": {{"auto_game_over": false}} (to script its own
                    // player_died trigger) the game-over screen comes up.
                    if (combatDirector_.inCombat()) combatDirector_.endEncounter();
                    triggers_.onEvent("player_died", {{{{"id", ev.targetId}}, {{"source", ev.attackerId}}}});
                    if (deathRespawn_) respawnIn_ = respawnDelay_;
                    if (loseAutoGameOver_) {{
                        LOG_INFO("{class_name}", "Player died — game over");
                        screen_.showGameOver();
                        if (engine_) updateCursorMode(*engine_);
                    }}
                    return;
                }}
                // A fallen COMPANION stays fallen: mark the party ledger so the next scene
                // load does not quietly resurrect them (Ravenmere run 6: Bram died to a
                // wolf on the farm and "rejoined at the player's side" in the barrow —
                // gap G-41). A long rest brings the party back (see long_rest).
                if (auto* member = rpgParty_.getMember(ev.targetId)) {{
                    rpgParty_.setAlive(ev.targetId, false);
                    LOG_INFO("{class_name}", "Companion '{{}}' has fallen — they return after a long rest", member->name);
                    triggers_.onEvent("companion_died", {{{{"id", ev.targetId}}, {{"name", member->name}}}});
                    if (combatDirector_.inCombat()) combatDirector_.removeCombatant(ev.targetId);
                    return;   // no kill XP for losing a friend
                }}
                // G-171: cleared stays cleared. Record the kill in the profile (it rides the save), keyed
                // by the scene it happened in, so this scene's loader skips the corpse next time. After
                // the companion early-return above: a fallen companion is the party's business, not the
                // ledger's.
                {{
                    auto* smgr = engine_ ? engine_->getSceneManager() : nullptr;
                    const auto* active = smgr ? smgr->getActiveScene() : nullptr;
                    playerProfile_.slain.record(active ? active->id : std::string(), ev.targetId);
                }}
                if (killXp_ > 0) grantXP(killXp_, ev.targetId.c_str());
                if (combatDirector_.inCombat()) {{
                    combatDirector_.removeCombatant(ev.targetId);
                    // CombatDirector owns the side map in both rulesets and
                    // auto-ends only when a side is empty. Initiative is
                    // intentionally empty in real-time mode, so inspecting its
                    // turn order here would declare victory after every kill.
                    if (!combatDirector_.inCombat()) {{
                        LOG_INFO("{class_name}", "Encounter won — last enemy fell ('{{}}')", ev.targetId);
                        victoryEmitted_ = true;
                        nlohmann::json victory = {{{{"last_kill", ev.targetId}}, {{"reason", "last_enemy_killed"}},
                                                   {{"encounter_id", activeEncounterId_}}}};
                        triggers_.onEvent("combat_victory", victory);
                        activeEncounterId_.clear();
                    }}
                }}
            }});
            if (npcManager_) npcManager_->setCombatSystem(combatSystem_.get());
            rangedWeapons_ = std::make_unique<Phyxel::Core::RangedWeaponSystem>(
                entityRegistry_.get(), combatSystem_.get());
            rangedWeapons_->setSegmentClearQuery([this](const glm::vec3& from,
                                                         const glm::vec3& to) {{
                auto* chunks = engine_ ? engine_->getChunkManager() : nullptr;
                // RangedWeaponSystem supplies an exact muzzle-to-aim segment.
                // canSee() is a feet-to-feet convenience that adds eye height;
                // using it here lifted bolts into low ceilings.
                return !chunks || Phyxel::AI::TacticalSpace::hasLineOfSight(
                    *chunks, from, to, 0.125f);
            }});
            // The projectile's look (incl. the weapon's projectileVisible / impact presentation) is the engine's shared
            // RangedWeaponHost, the same code the editor runs.
            Phyxel::Core::RangedWeaponHost::wireLaunchVisual(*rangedWeapons_, [this]() -> Phyxel::VfxSystem* {{
                return renderCoordinator_ ? renderCoordinator_->getVfxSystem() : nullptr;
            }}, entityRegistry_.get());
            auto bodyProvider = [this](Phyxel::Scene::Entity* e) -> Phyxel::Core::ITurnActorBody* {{
                Phyxel::Scene::AnimatedVoxelCharacter* ch = nullptr;
                if (auto* npc = dynamic_cast<Phyxel::Scene::NPCEntity*>(e)) ch = npc->getAnimatedCharacter();
                else ch = dynamic_cast<Phyxel::Scene::AnimatedVoxelCharacter*>(e);
                if (!ch) return nullptr;
                auto& slot = turnBodies_[ch];
                if (!slot) slot = std::make_unique<Phyxel::Scene::CharacterTurnBody>(ch);
                return slot.get();
            }};
            combatAI_.setCombatDirector(&combatDirector_);
            combatAI_.setParty(&rpgParty_);
            combatAI_.setEntityRegistry(entityRegistry_.get());
            combatAI_.setBodyProvider(bodyProvider);
            combatAI_.setCombatSystem(combatSystem_.get());
            // NPC casters (enemies AND companions): game.json "casters" maps an
            // entity id to {{class, level, spells}}; the AI casts from range and
            // spends real slots. Non-casters return null and behave as before.
            combatAI_.setCasterProvider([this](const std::string& id) -> Phyxel::Core::SpellcasterComponent* {{
                auto it = npcCasters_.find(id);
                return it == npcCasters_.end() ? nullptr : &it->second;
            }});
            combatAI_.setCastExecutor([this](const std::string& casterId, const std::string& spellId,
                                             const glm::vec3& targetPos, std::function<void()> onRelease) {{
                playCastVisualFor(characterOf(casterId), spellId, targetPos, std::move(onRelease));
            }});
            // Tactical profiles (game.json "combat_ai"): how each NPC FIGHTS —
            // target priority, kiting range, morale, healer thresholds.
            combatAI_.setTacticsProvider([this](const std::string& id) -> const Phyxel::Core::CombatTactics* {{
                auto it = npcTactics_.find(id);
                return it == npcTactics_.end() ? nullptr : &it->second;
            }});
            // The player's ARMOR CLASS is their sheet's — not the HP-based pseudo-AC that
            // made the wounded easier to hit (G-44). Companions/NPCs: 0 = let the AI use the
            // stat block or the fallback.
            combatAI_.setACProvider([this](const std::string& id) -> int {{
                return id == "player" ? playerSheet_.armorClass : 0;
            }});
            playerTurn_.setCombatDirector(&combatDirector_);
            playerTurn_.setEntityRegistry(entityRegistry_.get());
            playerTurn_.setBodyProvider(bodyProvider);
            playerTurn_.setCombatSystem(combatSystem_.get());
            playerTurn_.setWeaponItemProvider([this] {{ return playerWeaponId_; }});
            realTimePlayerCombat_.setCombatDirector(&combatDirector_);
            realTimePlayerCombat_.setEntityRegistry(entityRegistry_.get());
            realTimePlayerCombat_.setBodyProvider(bodyProvider);
            realTimePlayerCombat_.setCombatSystem(combatSystem_.get());
            realTimePlayerCombat_.setWeaponItemProvider([this] {{ return playerWeaponId_; }});
            partyCommands_.setParty(&rpgParty_);
            // Combat rounds (game.json combat.round_seconds / default_attack / auto_pause): an auto-pause rule
            // engages the same tactical pause Space does; round starts reach triggers.
            partyCommands_.setPauseRequester([this](const std::string& reason) {{
                if (realTimePlayerCombat_.paused()) return;
                realTimePlayerCombat_.setPaused(true);
                LOG_INFO("{class_name}", "Tactical auto-pause: {{}}", reason);
                triggers_.onEvent("combat_auto_paused", {{{{"reason", reason}}, {{"round", partyCommands_.round()}}}});
            }});
            partyCommands_.setSelectedTargetProvider([this](const std::string& actorId) {{
                return actorId == realTimePlayerCombat_.playerEntityId()
                    ? realTimePlayerCombat_.selectedTarget() : std::string();
            }});
            partyCommands_.setTargetAliveProvider([this](const std::string& id) {{
                auto* e = entityRegistry_ ? entityRegistry_->getEntity(id) : nullptr;
                const auto* h = e ? e->getHealthComponent() : nullptr;
                return e && (!h || h->isAlive());
            }});
            partyCommands_.setAiProvider([this](const std::string& actorId,
                    Phyxel::Core::PartyCommandController::AiPolicy policy)
                    -> std::optional<Phyxel::Core::PartyCommandController::Command> {{
                using Commands = Phyxel::Core::PartyCommandController;
                if (!combatDirector_.inCombat() || policy == Commands::AiPolicy::Hold)
                    return std::nullopt;
                if (policy == Commands::AiPolicy::Defensive) {{
                    auto* actor = entityRegistry_ ? entityRegistry_->getEntity(actorId) : nullptr;
                    const auto* health = actor ? actor->getHealthComponent() : nullptr;
                    if (!health || health->getHealthPercent() > 0.5f) return std::nullopt;
                }}
                const std::string target = realTimePlayerCombat_.nearestEnemy();
                if (target.empty()) return std::nullopt;
                Commands::Command command;
                command.type = Commands::ActionType::Attack;
                command.targetId = target;
                return command;
            }});
            partyCommands_.setExecutor([this, bodyProvider](
                    const Phyxel::Core::PartyCommandController::Command& command,
                    float dt) -> Phyxel::Core::PartyCommandController::ExecutionStatus {{
                using Commands = Phyxel::Core::PartyCommandController;
                if (!entityRegistry_) return Commands::ExecutionStatus::Failed;
                auto* actor = entityRegistry_->getEntity(command.actorId);
                if (!actor) return Commands::ExecutionStatus::Failed;
                if (command.type == Commands::ActionType::Item) {{
                    if (partyDispatched_.count(command.sequence))
                        return Commands::ExecutionStatus::Succeeded;
                    auto* health = actor->getHealthComponent();
                    if (!health || !inventory_.hasItem(command.actionId, command.quantity))
                        return Commands::ExecutionStatus::Failed;
                    inventory_.removeItem(command.actionId, command.quantity);
                    const float healed = health->heal(12.0f * static_cast<float>(command.quantity));
                    partyDispatched_.insert(command.sequence);
                    partyCommands_.reportFeedback("status", command,
                        command.actionId + " restored " + std::to_string(static_cast<int>(healed)) + " health");
                    return Commands::ExecutionStatus::Succeeded;
                }}
                if (!combatDirector_.inCombat() || command.targetId.empty())
                    return Commands::ExecutionStatus::Failed;
                auto setCompanionBodyOwned = [actor](bool owned) {{
                    auto* npc = dynamic_cast<Phyxel::Scene::NPCEntity*>(actor);
                    if (!npc) return;
                    npc->setBehaviorSuspended(owned);
                    if (owned) {{
                        // Follow/Patrol may have written movement immediately before the
                        // party executor took ownership. Clear that stale input so the
                        // commanded combat controller starts from a neutral body.
                        if (auto* character = npc->getAnimatedCharacter()) {{
                            character->setMoveVelocity(glm::vec3(0.0f));
                            character->setControlInput(0.0f, 0.0f, 0.0f);
                        }}
                    }}
                }};
                Phyxel::Core::RealTimePlayerCombat* controller = nullptr;
                if (command.actorId == "player") {{
                    controller = &realTimePlayerCombat_;
                }} else {{
                    auto& owned = partyCombatants_[command.actorId];
                    if (!owned) {{
                        owned = std::make_unique<Phyxel::Core::RealTimePlayerCombat>();
                        owned->setCombatDirector(&combatDirector_);
                        owned->setEntityRegistry(entityRegistry_.get());
                        owned->setCombatSystem(combatSystem_.get());
                        owned->setBodyProvider(bodyProvider);
                        owned->setPathProvider([this](const glm::vec3& from, const glm::vec3& to) {{
                            return clickToMove_.planPathNear(from, to);
                        }});
                    }}
                    controller = owned.get();
                    controller->setPlayerEntityId(command.actorId);
                }}
                std::string resolvedTarget = command.targetId;
                auto targetIsAlive = [this](const std::string& id) {{
                    auto* target = entityRegistry_ ? entityRegistry_->getEntity(id) : nullptr;
                    const auto* health = target ? target->getHealthComponent() : nullptr;
                    return target && (!health || health->isAlive());
                }};
                if (!targetIsAlive(resolvedTarget))
                    resolvedTarget = controller->nearestEnemy();
                if (resolvedTarget.empty() || !targetIsAlive(resolvedTarget)) {{
                    if (controller != &realTimePlayerCombat_)
                        setCompanionBodyOwned(false);
                    return Commands::ExecutionStatus::Failed;
                }}
                const auto* equipped = command.actorId == "player"
                    ? Phyxel::Core::ItemRegistry::instance().getItem(playerWeaponId_)
                    : nullptr;
                if (equipped && equipped->ranged.enabled) {{
                    // Keep ordinary queued fire on the weapon's authored cadence.
                    // Without this gate the next F press could finish its short
                    // draw/aim sequence while the previous hit's i-frames were
                    // still active, reporting a valid shot as world-blocked.
                    if (elapsed_ < partyRangedReadyAt_[command.actorId])
                        return Commands::ExecutionStatus::Running;
                    // A sticky selected target can be alive yet hidden behind an
                    // interior partition.  Ranged input must choose a target the
                    // authoritative muzzle can actually reach instead of staging
                    // and failing forever.  Prefer the selection when clear;
                    // otherwise deterministically retarget the nearest living
                    // authored hostile with range and voxel line of sight.
                    auto clearRangedTarget = [&](const std::string& id) {{
                        auto* candidate = entityRegistry_->getEntity(id);
                        if (!candidate || !targetIsAlive(id)) return false;
                        glm::vec3 muzzle = actor->getPosition() + glm::vec3(0.0f, 1.15f, 0.0f);
                        if (command.actorId == "player" && playerHeldItem_)
                            playerHeldItem_->worldPoint(equipped->ranged.muzzleAnchor, muzzle);
                        const glm::vec3 aim = candidate->getPosition() + glm::vec3(0.0f, 0.9f, 0.0f);
                        if (glm::length(aim - muzzle) > equipped->ranged.range) return false;
                        auto* chunks = engine_ ? engine_->getChunkManager() : nullptr;
                        return !chunks || Phyxel::AI::TacticalSpace::hasLineOfSight(
                            *chunks, muzzle, aim, 0.125f);
                    }};
                    if (!clearRangedTarget(resolvedTarget)) {{
                        std::vector<std::pair<float, std::string>> candidates;
                        for (const auto& id : authoredHostiles_) {{
                            if (id == resolvedTarget || !clearRangedTarget(id)) continue;
                            auto* candidate = entityRegistry_->getEntity(id);
                            const glm::vec3 d = candidate->getPosition() - actor->getPosition();
                            candidates.emplace_back(glm::dot(d, d), id);
                        }}
                        std::sort(candidates.begin(), candidates.end(),
                            [](const auto& a, const auto& b) {{
                                if (a.first != b.first) return a.first < b.first;
                                return a.second < b.second;
                            }});
                        if (candidates.empty()) return Commands::ExecutionStatus::Failed;
                        resolvedTarget = candidates.front().second;
                    }}
                    auto publishRangedPose = [&](const char* semantic) {{
                        if (auto* character = characterOf(command.actorId))
                            semanticAnimations_.apply(semantic, *character);
                        if (rangedWeapons_)
                            rangedWeapons_->recordCue(command.actorId, resolvedTarget,
                                                       playerWeaponId_, semantic);
                    }};
                    auto stage = partyRangedStage_.find(command.sequence);
                    if (stage == partyRangedStage_.end()) {{
                        partyRangedStage_[command.sequence] = 1;
                        partyRangedTimer_[command.sequence] = 0.0f;
                        publishRangedPose("ranged_draw");
                        return Commands::ExecutionStatus::Running;
                    }}
                    float& timer = partyRangedTimer_[command.sequence];
                    timer += dt;
                    if (stage->second == 1 && timer >= 0.10f) {{
                        stage->second = 2;
                        timer = 0.0f;
                        publishRangedPose("ranged_aim");
                        return Commands::ExecutionStatus::Running;
                    }}
                    if (stage->second == 2 && timer >= 0.14f) {{
                        // Damage from another combatant can begin target i-frames
                        // during our draw/aim wind-up. Hold the staged release
                        // until the authoritative damage funnel can accept it;
                        // this is a temporary combat state, not a blocked ray.
                        if (combatSystem_ && combatSystem_->isInvulnerable(resolvedTarget))
                            return Commands::ExecutionStatus::Running;
                        publishRangedPose("ranged_release");
                        const bool fired = fireRangedWeapon(
                            command.actorId, playerWeaponId_, resolvedTarget);
                        if (fired)
                            partyRangedReadyAt_[command.actorId] =
                                elapsed_ + equipped->ranged.cooldown;
                        publishRangedPose("ranged_stance");
                        partyRangedStage_.erase(command.sequence);
                        partyRangedTimer_.erase(command.sequence);
                        Commands::Command resolvedCommand = command;
                        resolvedCommand.targetId = resolvedTarget;
                        partyCommands_.reportFeedback(fired ? "released" : "blocked",
                            resolvedCommand, fired ? "Ranged shot released" : "Ranged shot blocked");
                        return fired ? Commands::ExecutionStatus::Succeeded
                                     : Commands::ExecutionStatus::Failed;
                    }}
                    return Commands::ExecutionStatus::Running;
                }}
                if (!partyDispatched_.count(command.sequence)) {{
                    if (controller != &realTimePlayerCombat_)
                        setCompanionBodyOwned(true);
                    if (!controller->queueAttack(resolvedTarget)) {{
                        if (controller != &realTimePlayerCombat_)
                            setCompanionBodyOwned(false);
                        return Commands::ExecutionStatus::Failed;
                    }}
                    partyDispatched_.insert(command.sequence);
                    return Commands::ExecutionStatus::Running;
                }}
                if (controller != &realTimePlayerCombat_) controller->tick(dt);
                if (controller->queuedCount() > 0) return Commands::ExecutionStatus::Running;
                if (controller != &realTimePlayerCombat_)
                    setCompanionBodyOwned(false);
                std::string outcome = "completed";
                float damage = 0.0f;
                if (!controller->events().empty()) {{
                    const auto& event = controller->events().back();
                    outcome = event.type;
                    damage = event.damage;
                }}
                Commands::Command resolvedCommand = command;
                resolvedCommand.targetId = resolvedTarget;
                partyCommands_.reportFeedback(outcome, resolvedCommand,
                    outcome == "hit" ? ("Hit for " + std::to_string(static_cast<int>(damage)) + " damage") :
                    outcome == "miss" ? "Attack missed" :
                    outcome == "cancelled" ? "Action cancelled" : "Action completed");
                partyDispatched_.erase(command.sequence);
                return outcome == "cancelled" ? Commands::ExecutionStatus::Failed
                                               : Commands::ExecutionStatus::Succeeded;
            }});
            // Click-to-move (G-75): the player walks the SAME NavGraph route the NPCs
            // walk, through the same body adapter the TurnActor drives in combat.
            clickToMove_.setBodyProvider([this, bodyProvider]() -> Phyxel::Core::ITurnActorBody* {{
                return playerCharacter_ ? bodyProvider(playerCharacter_) : nullptr;
            }});
            clickToMove_.setGraphProvider([this]() -> const Phyxel::Core::NavGraph* {{
                // A scene with no graph yet builds one on first use (EndarSpire2 2027-01-01: without it a combat
                // approach walked a straight line and the step-up climbed the wall), as the editor does.
                if (npcManager_ && !npcManager_->getNavGraph()) npcManager_->buildNavGrid();
                return npcManager_ ? npcManager_->getNavGraph() : nullptr;
            }});
            // The world continues past the play-area wall (streamed surround); a click out
            // there walks to the nearest point inside the bounds instead of into the wall.
            clickToMove_.setPlayBoundsProvider([this]() -> Phyxel::Core::PlayBounds {{
                auto* cm = engine_ ? engine_->getChunkManager() : nullptr;
                return cm ? cm->effectivePlayBounds() : Phyxel::Core::PlayBounds{{}};
            }});
            // Combat moves walk the SAME route (G-136: a straight line into a fence or a
            // tree stalled short of the click), and the ground pick lands on the voxel
            // surface under the cursor rather than a plane at the player's feet.
            playerTurn_.setPathProvider([this](const glm::vec3& from, const glm::vec3& to) {{
                return clickToMove_.planPath(from, to);
            }});
            realTimePlayerCombat_.setPathProvider([this](const glm::vec3& from,
                                                          const glm::vec3& to) {{
                return clickToMove_.planPathNear(from, to);   // a stair step can be an unconnected pocket
            }});
            playerTurn_.setSolidProvider([this](const glm::ivec3& c) {{
                auto* cm = engine_ ? engine_->getChunkManager() : nullptr;
                return cm && cm->hasVoxelAt(c);
            }});
            // G-139: a combat move must not walk the player out of the fight. The scene-exit
            // regions are off limits for the whole turn -- a region trigger fires on ENTRY, so
            // the controller checks every waypoint, not just where the move ends. Out of combat
            // this filter is never consulted, so walking out normally is unaffected.
            // G-147: zoomed fully in the camera sits at the character's eyes, and a wall can
            // push the boom into the torso at any zoom. Either way the body would clip through the
            // near plane, so the renderer drops it from the main pass while the camera is inside
            // it. The shadow stays.
            if (renderCoordinator_)
                renderCoordinator_->setCameraOwnerProvider(
                    [this]() -> Phyxel::Scene::RagdollCharacter* {{ return playerCharacter_; }});

            playerTurn_.setDestinationFilter([this](const glm::vec3& p) {{
                for (const auto& ex : triggers_.exitRegions()) {{
                    const auto& r = ex.region;
                    if (!r.contains("from") || !r.contains("to")) continue;
                    const float x0 = std::min(r["from"].value("x", 0.0f), r["to"].value("x", 0.0f));
                    const float x1 = std::max(r["from"].value("x", 0.0f), r["to"].value("x", 0.0f));
                    const float y0 = std::min(r["from"].value("y", 0.0f), r["to"].value("y", 0.0f));
                    const float y1 = std::max(r["from"].value("y", 0.0f), r["to"].value("y", 0.0f));
                    const float z0 = std::min(r["from"].value("z", 0.0f), r["to"].value("z", 0.0f));
                    const float z1 = std::max(r["from"].value("z", 0.0f), r["to"].value("z", 0.0f));
                    // A shade of margin, because the mover stops within an arrival radius of the
                    // waypoint rather than exactly on it.
                    const float m = 0.5f;
                    if (p.x >= x0 - m && p.x <= x1 + m &&
                        p.y >= y0 - 2.0f && p.y <= y1 + 2.0f &&
                        p.z >= z0 - m && p.z <= z1 + m) return false;
                }}
                return true;
            }});
            // G-139: no scene change while an encounter is running. This is the engine's own
            // chokepoint, so it holds for region triggers, menu buttons and the test API alike --
            // not just for the combat move that surfaced it. The fight has to end first; the
            // region will fire again on the next entry.
            if (auto* smg = engine_ ? engine_->getSceneManager() : nullptr) {{
                smg->setTransitionGuard([this](const std::string& scene, std::string& reason) {{
                    (void)scene;
                    if (combatDirector_.inCombat()) {{
                        reason = "an encounter is running";
                        return false;
                    }}
                    return true;
                }});
            }}
            // Spellcasting in the SHIPPED game: the registry only auto-loaded in
            // the editor before, so every cast failed "Unknown spell" here.
            if (Phyxel::Core::SpellRegistry::instance().count() == 0)
                Phyxel::Core::SpellRegistry::instance().loadFromDirectory("resources/spells");
            // Cast visual: animation via SpellAnimMapper + VFX via the
            // VfxDirector, damage applied at the release frame — the same
            // playCastVisual flow the editor host runs (Application.cpp ~5558).
            playerTurn_.setCastExecutor(
                [this](const std::string& spellId, const std::string&,
                       const glm::vec3& targetPos, std::function<void()> onRelease) {{
                    playCastVisual(spellId, targetPos, std::move(onRelease));
                }});

            // Declarative trigger actions (game.json "triggers"): wire to the shell.
            // Conditions like {{when: {{event: "player_jumped"}}}} can drive
            // show_victory / show_credits / transition_scene / quit_game with no code.
            // Vocabulary is EDITOR-PARITY (StandaloneParityGaps.md §3): a game.json
            // authored + tested in the editor must not change behavior when packaged.
            triggers_.setActionExecutor([this](const nlohmann::json& a, const std::string& tid) {{
                const std::string type = a.value("type", "");
                if (type == "set_ambient_emitter" || type == "set_ambient_emitter_active") {{
                    // {{"type":"set_ambient_emitter","id":"alarm","active":true}} (editor parity)
                    const std::string eid = a.value("id", std::string());
                    auto* em = engine_ ? engine_->getAmbientEmitters() : nullptr;
                    if (!a.contains("active") || !a["active"].is_boolean())
                        triggers_.reportActionFailure(type, tid, "set_ambient_emitter needs a boolean 'active'");
                    else if (!em || !em->setActive(eid, a["active"].get<bool>()))
                        triggers_.reportActionFailure(type, tid, "no ambient emitter '" + eid + "'");
                    return;
                }}
                if (type == "set_locale") {{
                    // {{"type":"set_locale","locale":"de"}} - switch the game's language (docs/Localization.md)
                    std::string err;
                    if (!Phyxel::Core::Localization::instance().setLocale(a.value("locale", std::string()), &err))
                        triggers_.reportActionFailure(type, tid, err);
                    return;
                }}
                if (type == "set_ambient_vfx" || type == "set_ambient_vfx_active") {{
                    // {{"type":"set_ambient_vfx","id":"campfire","active":false}} (editor parity; docs/AmbientVfx.md)
                    const std::string vid = a.value("id", std::string());
                    auto* av = engine_ ? engine_->getAmbientVfx() : nullptr;
                    if (!a.contains("active") || !a["active"].is_boolean())
                        triggers_.reportActionFailure(type, tid, "set_ambient_vfx needs a boolean 'active'");
                    else if (!av || !av->setActive(vid, a["active"].get<bool>()))
                        triggers_.reportActionFailure(type, tid, "no ambient vfx '" + vid + "'");
                    return;
                }}
                if (type == "set_fixture_enabled") {{
                    // {{"type":"set_fixture_enabled","id":"bridge_terminal","enabled":true}} (editor parity)
                    const std::string fid = a.value("id", std::string());
                    if (!a.contains("enabled") || !a["enabled"].is_boolean())
                        triggers_.reportActionFailure(type, tid, "set_fixture_enabled needs a boolean 'enabled'");
                    else if (!worldFixtures_.setEnabled(fid, a["enabled"].get<bool>()))
                        triggers_.reportActionFailure(type, tid, "no fixture '" + fid + "'");
                    return;
                }}
                if (type == "transition_scene") {{
                    auto* sm = engine_ ? engine_->getSceneManager() : nullptr;
                    const std::string target = a.value("target", a.value("scene_id", ""));
                    if (sm && sm->hasManifest() && !target.empty()) sm->transitionTo(target);
                }} else if (type == "quit_game") {{
                    auto* w = engine_ ? engine_->getWindowManager() : nullptr;
                    if (w) glfwSetWindowShouldClose(w->getHandle(), GLFW_TRUE);
                }} else if (type == "show_victory") {{
                    screen_.showVictory();
                    if (engine_) updateCursorMode(*engine_);
                }} else if (type == "show_credits") {{
                    screen_.showCredits();
                    if (engine_) updateCursorMode(*engine_);
                }} else if (type == "show_game_over") {{
                    // Authorable lose condition (a timer ran out, an ally you had to
                    // protect died, …) — the fail twin of show_victory (G-38).
                    if (combatDirector_.inCombat()) combatDirector_.endEncounter();
                    screen_.showGameOver();
                    if (engine_) updateCursorMode(*engine_);
                }} else if (type == "show_narrative" || type == "show_tutorial") {{
                    // Blocking story beat from a trigger/dialogue action:
                    // {{"type":"show_narrative","title":"...","text":["..."],
                    //  "button":"Continue","after":"victory"}}.
                    // `after` is resume|victory|credits|main_menu. The card owns
                    // input until its button, Enter, or Space acknowledges it.
                    // show_tutorial = the same card with an id and after "resume"; both validated by the code the
                    // editor uses (core/HostActions.h narrativeCard). Acknowledging emits narrative_closed
                    // (+ tutorial_closed for a tutorial).
                    std::string err;
                    nlohmann::json card;
                    if (!Phyxel::Core::HostActions::narrativeCard(a, &card, &err)) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }} else if (card["kind"] == "tutorial" && !settings_.tutorials) {{
                        // The player turned tutorials off: no card; triggers waiting on tutorial_closed still fire.
                        const nlohmann::json done = {{{{"id", card["id"]}}, {{"title", card.value("title", std::string())}},
                                                     {{"kind", "tutorial"}}, {{"trigger", tid}}, {{"skipped", true}}}};
                        LOG_INFO("{class_name}", "Tutorial skipped (tutorials are off): {{}}", done.dump());
                        for (const char* e : {{"tutorial_skipped", "narrative_closed", "tutorial_closed"}}) triggers_.onEvent(e, done);
                    }} else {{
                        const std::string after = card.value("after", std::string("resume"));
                        narrative_ = card;
                        narrative_["trigger"] = tid;
                        triggers_.onEvent(card["kind"] == "tutorial" ? "tutorial_shown" : "narrative_shown",
                                          {{{{"id", card["id"]}}, {{"title", card.value("title", std::string())}}, {{"kind", card["kind"]}}}});
                        pendingRunScene_.clear();
                        pendingNarrativeOutcome_ = after;
                        narrativeKeyHeld_ = true;
                        screen_.setState(Phyxel::UI::ScreenState::Narrative);
                        if (engine_) updateCursorMode(*engine_);
                        LOG_INFO("{class_name}", "Narrative card shown: '{{}}' -> {{}} (trigger '{{}}')",
                                 narrative_.value("title", ""), after, tid);
                    }}
                }} else if (type == "show_equipment") {{
                    // The equipment screen (core/EquipmentScreen.h + module hud_equipment), shared with the editor. The
                    // player's main hand is the selected hotbar slot; head/chest/legs/feet/off hand are playerArmor_.
                    std::string err;
                    nlohmann::json card;
                    if (!Phyxel::Core::EquipmentScreen::parse(a, &card, &err)) {{
                    }} else {{
                        Phyxel::Core::EquipmentScreen::Target t;
                        const std::string who = card.value("character", std::string("player"));
                        t.id = who;
                        if (who == "player") {{
                            t.name = "Player";
                            t.slots = &playerArmor_;
                            t.hostSlots = {{Phyxel::Core::EquipSlot::MainHand}};
                            t.handGet = [this](Phyxel::Core::EquipSlot) -> std::string {{
                                const auto st = inventory_.getSlot(inventory_.getSelectedSlot());
                                if (!st || st->itemId.empty() || st->count <= 0) return std::string();
                                const auto* d = Phyxel::Core::ItemRegistry::instance().getItem(st->itemId);
                                return d && d->equipSlot == Phyxel::Core::EquipSlot::MainHand ? st->itemId : std::string();
                            }};
                            t.handSet = [this](Phyxel::Core::EquipSlot, const std::string& item, std::string* e) -> bool {{
                                if (item.empty()) {{
                                    for (int i = 0; i < Phyxel::Core::Inventory::HOTBAR_SIZE; ++i) {{
                                        const auto st = inventory_.getSlot(i);
                                        if (!st || st->itemId.empty() || st->count <= 0) {{ inventory_.setSelectedSlot(i); return true; }}
                                    }}
                                    if (e) *e = "no empty hotbar slot to put the main hand away";
                                    return false;
                                }}
                                int at = -1;
                                for (int i = 0; i < inventory_.size() && at < 0; ++i) {{
                                    const auto st = inventory_.getSlot(i);
                                    if (st && st->itemId == item && st->count > 0) at = i;
                                }}
                                if (at < 0) {{ if (e) *e = "'" + item + "' is not in the inventory"; return false; }}
                                if (at < Phyxel::Core::Inventory::HOTBAR_SIZE) {{ inventory_.setSelectedSlot(at); return true; }}
                                const int sel = inventory_.getSelectedSlot();
                                const auto a0 = inventory_.getSlot(sel);
                                const auto b0 = inventory_.getSlot(at);
                                inventory_.setSlot(sel, b0);
                                inventory_.setSlot(at, a0);
                                return true;
                            }};
                        }} else if (auto* npc = npcManager_ ? npcManager_->getNPC(who) : nullptr) {{
                            t.name = who;
                            if (const auto* m = rpgParty_.getMember(who); m && !m->name.empty()) t.name = m->name;
                            t.slots = &npc->getEquipment();
                        }} else {{
                            err = "show_equipment: no character '" + who + "' (player or an NPC id)";
                        }}
                        if (err.empty()) {{
                            card["trigger"] = tid;
                            equipScreen_.open(card, std::move(t));
                            screen_.setState(Phyxel::UI::ScreenState::Inventory);
                            if (engine_) updateCursorMode(*engine_);
                            triggers_.onEvent("equipment_shown", {{{{"id", card["id"]}}, {{"character", who}}, {{"trigger", tid}}}});
                        }}
                    }}
                    if (!err.empty()) {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                }} else if (type == "set_character_preview") {{
                    // A menu image's live 3D character (ui/CharacterPreview.h): rig / clip / turn from a button or trigger.
                    std::string err;
                    if (!Phyxel::UI::setCharacterPreview(a.value("id", std::string()), a, &err)) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "show_party_selection") {{
                    // A blocking party roster to choose from, shared with the editor (core/HostActions.h
                    // partySelectionCard). It is a Narrative-state screen ("party_select"): the world waits, the cursor is
                    // free; a row (or keys 1-8) emits party_selection_confirmed, Cancel party_selection_cancelled.
                    std::string err;
                    nlohmann::json card;
                    if (screen_.getState() == Phyxel::UI::ScreenState::Narrative) {{
                        err = "show_party_selection: another card is open";
                    }} else if (Phyxel::Core::HostActions::partySelectionCard(a, &rpgParty_, &card, &err)) {{
                        partySelect_ = card;
                        partySelect_["trigger"] = tid;
                        partySelectKeyHeld_ = true;
                        screen_.setState(Phyxel::UI::ScreenState::Narrative);
                        if (engine_) updateCursorMode(*engine_);
                        triggers_.onEvent("party_selection_shown", {{{{"id", card["id"]}}, {{"options", card["options"]}}, {{"trigger", tid}}}});
                        err.clear();
                    }}
                    if (!err.empty()) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "set_npc_behavior") {{
                    // Shared with the editor (GameDefinitionLoader::setNpcBehavior): a staged NPC turns hostile on cue,
                    // with its game.json loadout. {{"type":"set_npc_behavior","npc":"Guard","behavior":"combat"}}
                    std::string err;
                    auto* npc = npcManager_ ? npcManager_->getNPC(a.value("npc", a.value("name", std::string()))) : nullptr;
                    const bool ok = npc
                        ? Phyxel::Core::GameDefinitionLoader::setNpcBehavior(npc, a, gameSubsystems_, &err)
                        : (err = "set_npc_behavior: no NPC '" + a.value("npc", a.value("name", std::string())) + "'", false);
                    if (!ok) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "set_hud_visible") {{
                    // Shared with the editor (Core::HostActions::setHudVisible): cutscene HUD hide / exact restore.
                    std::string err;
                    if (Phyxel::Core::HostActions::setHudVisible(a, renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr, &err))
                        triggers_.onEvent("hud_visibility", {{{{"visible", a["visible"].get<bool>()}}}});
                    else {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "clear_region" || type == "fill_region") {{
                    // Shared with the editor (Core::HostActions::regionEdit): authored destruction / repair.
                    std::string err;
                    size_t changed = 0;
                    if (Phyxel::Core::HostActions::regionEdit(a, voxFoundWorld(), &changed, &err))
                        triggers_.onEvent("region_edited", {{{{"type", type}}, {{"changed", changed}}, {{"trigger", tid}}}});
                    else {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (Phyxel::Core::PlayerFeedback::isFeedbackAction(type)) {{
                    // Shared with the editor (core/PlayerFeedback.h): camera_shake / attach_effect.
                    std::string err;
                    Phyxel::Core::PlayerFeedback::Events evs;
                    if (playerFeedback_.start(a, [this](const std::string& id, glm::vec3& out) {{ return resolveActorPosition_(id, out); }},
                                              &evs, &err)) {{
                        for (auto& [n, d] : evs) triggers_.onEvent(n, d);
                    }} else {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "spawn_item") {{
                    // Shared with the editor (Core::HostActions::spawnItem): a pickup item prop.
                    std::string err, propId;
                    if (Phyxel::Core::HostActions::spawnItem(a, itemProps_.get(), placedObjects_.get(), &propId, &err))
                        triggers_.onEvent("item_spawned", {{{{"item", a.value("item", std::string())}}, {{"prop_id", propId}},
                                                           {{"id", a.value("id", std::string())}}, {{"trigger", tid}}}});
                    else {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                }} else if (type == "spawn_effect") {{
                    // Shared with the editor (Core::HostActions): {{"type":"spawn_effect","effect":"explosion",
                    //   "position":{{x,y,z}}}} (+ optional "scale", "duration" seconds).
                    std::string err;
                    if (!Phyxel::Core::HostActions::spawnEffect(a, renderCoordinator_ ? renderCoordinator_->getVfxSystem() : nullptr, &err))
                        {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                }} else if (type == "play_sound" || type == "start_dialogue" ||
                           type == "lock_door" || type == "unlock_door") {{
                    // Shared with the editor (Core::HostActions), so the two hosts never drift:
                    //   {{"type":"play_sound","event":"ui.click"}} or {{"type":"play_sound","file":"voices/l1.wav","channel":"Voice"}}
                    //   (+ optional "volume", "position"{{x,y,z}});
                    //   {{"type":"start_dialogue","npc":"Guide"}} starts the NPC's attached dialogue tree.
                    std::string err;
                    //   {{"type":"lock_door","door":"bay_door"}} / {{"type":"unlock_door","door":"bay_door"}}.
                    const bool ok = type == "play_sound"
                        ? Phyxel::Core::HostActions::playSound(a, engine_ ? engine_->getAudioSystem() : nullptr,
                                                               engine_ ? engine_->getSoundRegistry() : nullptr, &err)
                        : type == "start_dialogue"
                        ? Phyxel::Core::HostActions::startNpcDialogue(a, npcManager_.get(), dialogueSystem_.get(), &err)
                        : Phyxel::Core::HostActions::setDoorLock(a, doorManager_.get(), &err);
                    if (!ok) {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                }} else if (type == "start_cinematic") {{
                    nlohmann::json definition = nlohmann::json::object();
                    if (a.contains("timeline") && a["timeline"].is_object())
                        definition = a["timeline"];
                    else {{
                        const std::string id = a.value("id", a.value("timeline_id", ""));
                        if (!id.empty() && cinematicDefinitions_.is_object() &&
                            cinematicDefinitions_.contains(id))
                            definition = cinematicDefinitions_[id];
                    }}
                    std::string error;
                    if (!cinematicTimeline_.start(definition, &error))
                        LOG_WARN("{class_name}", "start_cinematic failed: {{}} (trigger '{{}}')", error, tid);
                }} else if (type == "cancel_cinematic") {{
                    const std::string id = a.value("id", a.value("timeline_id", ""));
                    const std::string owner = a.value("owner", "");
                    const bool cancelled = !owner.empty()
                        ? cinematicTimeline_.cancelOwner(owner, a.value("reason", "host_cancel"))
                        : cinematicTimeline_.cancel(id, a.value("reason", "host_cancel"));
                    if (!cancelled)
                        LOG_WARN("{class_name}", "cancel_cinematic found no active id/owner '{{}}'/'{{}}'", id, owner);
                }} else if (type == "cinematic_event") {{
                    cinematicTimeline_.onEvent(a.value("event", ""),
                        a.value("data", nlohmann::json::object()));
                }} else if (type == "award_xp" || type == "set_xp" || type == "level_up_player") {{
                    // Scripted progression (Core::PlayerProgression, shared with the editor)
                    Phyxel::Core::PlayerProgression::Events ev;
                    std::string err;
                    bool handled = false;
                    if (Phyxel::Core::PlayerProgression::runAction(a, &playerSheet_, progressionAutoLevel_, &ev, &err, &handled))
                        emitProgressionEvents(ev);
                    else {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "hud_panel") {{
                    // Open/close/toggle an authored HUD panel ("visibleWhen": "panel.<name>"), as the editor does.
                    const std::string name = a.value("name", std::string());
                    const std::string op = a.value("op", std::string("toggle"));
                    if (name.empty() || (op != "open" && op != "close" && op != "toggle") || !renderCoordinator_) {{
                        const std::string err = "hud_panel needs name and op open|close|toggle";
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }} else {{
                        auto& hd = renderCoordinator_->hudData();
                        hd.setPanelOpen(name, op == "open" ? true : op == "close" ? false : !hd.panelOpen(name));
                    }}
                }} else if (type == "set_story_variable_random_choice") {{
                    // One of an authored list into a story string (Core::HostActions, shared with the editor)
                    std::string err;
                    if (!Phyxel::Core::HostActions::randomChoiceStoryVariable(
                            a, storyEngine_ ? &storyEngine_->getWorldState() : nullptr, &err)) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "adjust_story_variable") {{
                    // +/- with bounds and a point pool (Core::HostActions, shared with the editor)
                    std::string err;
                    if (!Phyxel::Core::HostActions::adjustStoryVariable(
                            a, storyEngine_ ? &storyEngine_->getWorldState() : nullptr, &err)) {{
                        LOG_INFO("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "set_story_variable") {{
                    // {{"type":"set_story_variable","name":"flag","value":true}}
                    const std::string name = a.value("name", "");
                    if (storyEngine_ && !name.empty() && a.contains("value")) {{
                        const auto& val = a["value"];
                        auto& ws = storyEngine_->getWorldState();
                        if      (val.is_boolean())        ws.setVariable(name, val.get<bool>());
                        else if (val.is_number_integer()) ws.setVariable(name, val.get<int>());
                        else if (val.is_number_float())   ws.setVariable(name, val.get<float>());
                        else if (val.is_string())         ws.setVariable(name, val.get<std::string>());
                    }}
                }} else if (Phyxel::Core::HostActions::isObjectiveAction(type)) {{
                    // add / complete / fail / remove / reveal / hide - shared with the editor (Core::HostActions).
                    // Quest chains: author later steps "hidden": true and reveal_objective them (Ravenmere G-06).
                    std::string err;
                    if (!Phyxel::Core::HostActions::objectiveAction(a, &objectiveTracker_, &err)) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "auto_pause_event") {{
                    const std::string r = a.value("rule", std::string());
                    if (r.empty()) triggers_.reportActionFailure(type, tid, "auto_pause_event needs a 'rule'");
                    else partyCommands_.notifyAutoPauseEvent(r, a.value("detail", std::string()));
                }} else if (type == "rebind") {{
                    // {{"type":"rebind","binding":"<Action>"}} from a HUD module or a trigger (same as the editor).
                    const std::string b = a.value("binding", std::string());
                    if (b.empty()) triggers_.reportActionFailure(type, tid, "rebind needs a 'binding' (an action name)");
                    else Phyxel::UI::beginRebind(b);
                }} else if (type == "save_game") {{
                    // Authorable save point: {{"type":"save_game"}} persists the
                    // player profile to the active scene's world DB; with "slot" it is also a named save slot.
                    savePlayerProfile();
                    if (a.contains("slot") && a["slot"].is_string()) {{
                        // "new" / "selected" / a row index, and a display name from a story variable ("nameVar"),
                        // same as the editor (EndarSpire2 2027-01-02: an in-game Save screen).
                        const std::string pd = Phyxel::Core::AssetManager::instance().projectDir();
                        const std::string slot = Phyxel::Core::SaveSlots::resolveForWrite(pd, a["slot"].get<std::string>());
                        std::string name = a.value("name", slot);
                        if (a.contains("nameVar") && a["nameVar"].is_string() && storyEngine_) {{
                            const auto* v = storyEngine_->getWorldState().getVariable(a["nameVar"].get<std::string>());
                            if (v) if (const auto* s = std::get_if<std::string>(&v->value); s && !s->empty()) name = *s;
                        }}
                        const nlohmann::json r = writeSaveSlot(slot, name);
                        if (r.contains("error")) triggers_.reportActionFailure(type, tid, r["error"].get<std::string>());
                        else Phyxel::Core::SaveSlots::selectSlot(pd, slot);
                    }}
                }} else if (type == "load_slot") {{
                    // {{"type":"load_slot","slot":"<name or list index>"}}
                    std::string which = a.contains("slot") ? (a["slot"].is_string() ? a["slot"].get<std::string>()
                                       : (a["slot"].is_number_integer() ? std::to_string(a["slot"].get<int>()) : std::string())) : std::string();
                    const nlohmann::json r = loadSaveSlot(which);
                    if (r.contains("error")) triggers_.reportActionFailure(type, tid, r["error"].get<std::string>());
                }} else if (type == "long_rest") {{
                    // Authorable rest: {{"type":"long_rest"}} restores all spell
                    // slots (an inn bed, a campfire, a chapter break).
                    playerCaster_.onLongRest();
                    refreshSpellbar();
                    LOG_INFO("{class_name}", "Long rest: {{}} slot(s) restored",
                             playerCaster_.slots().totalRemaining());
                    // House rule for a short game: a long rest also brings fallen
                    // companions back (they respawn at the player's side on the next
                    // scene load). Heals the player to full as well.
                    for (const auto& m : rpgParty_.getMembers()) {{
                        if (!m.isAlive) {{
                            rpgParty_.setAlive(m.entityId, true);
                            LOG_INFO("{class_name}", "Long rest: '{{}}' recovers and will rejoin at the next area", m.name);
                        }}
                    }}
                    if (playerCharacter_)
                        if (auto* hc = playerCharacter_->getHealthComponent()) hc->setHealth(hc->getMaxHealth());
                    triggers_.onEvent("long_rest", nlohmann::json::object());
                }} else if (type == "unlock_door" || type == "lock_door" ||
                           type == "open_door" || type == "close_door" ||
                           type == "toggle_door") {{
                    // Shared with the editor (Core::HostActions): the authored game.json door id
                    // ("door", or "id"/"door_id"); unknown door or opening a locked door is a reported failure.
                    std::string err;
                    const bool ok = (type == "unlock_door" || type == "lock_door")
                        ? Phyxel::Core::HostActions::setDoorLock(a, doorManager_.get(), &err)
                        : Phyxel::Core::HostActions::moveDoor(a, doorManager_.get(), &err);
                    if (ok && type == "unlock_door" && a.value("open", false)) {{
                        nlohmann::json openAction = a;
                        openAction["type"] = "open_door";
                        Phyxel::Core::HostActions::moveDoor(openAction, doorManager_.get(), &err);
                    }}
                    if (!ok) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "give_item") {{
                    // Authorable loot: {{"type":"give_item","id":"moonpetal_remedy","count":1}}
                    const std::string id = a.value("id", "");
                    const int count = a.value("count", 1);
                    if (!id.empty() && (id == "gold" || id == "gp" || id == "gold_crown" || id == "gold_crowns" || id == "coins")) {{
                        // Money is money (CurrencySystem), not a 64-stack in a hotbar slot.
                        wallet_.addCoins(0, 0, 0, count, 0);
                        LOG_INFO("{class_name}", "Gold received: {{}} gp (trigger '{{}}') -> {{}}", count, tid, wallet_.toString());
                        triggers_.onEvent("item_received", {{{{"id", id}}, {{"count", count}}}});
                    }} else if (!id.empty()) {{
                        const int leftover = inventory_.addItem(id, count);
                        LOG_INFO("{class_name}", "Item received: {{}} x{{}} (trigger '{{}}')", id, count - leftover, tid);
                        triggers_.onEvent("item_received", {{{{"id", id}}, {{"count", count - leftover}}}});
                    }}
                }} else if (type == "equip_item") {{
                    const std::string id = a.value("id", "");
                    if (!equipPlayerItem(id))
                        LOG_WARN("{class_name}", "equip_item: unavailable '{{}}' (trigger '{{}}')", id, tid);
                    else
                        triggers_.onEvent("item_equipped", {{{{"id", id}}}});
                }} else if (type == "remove_item") {{
                    const std::string id = a.value("id", "");
                    if (!id.empty()) inventory_.removeItem(id, a.value("count", 1));
                }} else if (type == "set_world_overlays_visible" ||
                           type == "set_nameplates_visible") {{
                    // Authored cinematic composition: suppress world-space nameplates,
                    // speech bubbles and interaction prompts without disabling the HUD.
                    // The nameplate spelling remains a compatibility alias.
                    // {{"type":"set_world_overlays_visible","visible":false}}.
                    worldOverlaysVisible_ = a.value("visible", true);
                    LOG_INFO("{class_name}", "World overlays {{}} (trigger '{{}}')",
                             worldOverlaysVisible_ ? "shown" : "hidden", tid);
                }} else if (type == "set_camera_pose") {{
                    // Authored fixed camera for short story beats, resolved by the code shared with the
                    // editor (Core::HostActions::resolveCameraPose, incl. the optional CinematicCameraSolver
                    // "validation"): {{"type":"set_camera_pose","position":{{"x":1,"y":2,"z":3}},
                    //   "yaw":-90,"pitch":-10,"projection":"perspective","fov":50}}.
                    Phyxel::Core::HostActions::CameraContext ctx;
                    ctx.npcs = npcManager_.get();
                    ctx.player = playerCharacter_;
                    if (auto* window = engine_ ? engine_->getWindowManager() : nullptr;
                        window && window->getHeight() > 0)
                        ctx.aspect = static_cast<float>(window->getWidth()) /
                                     static_cast<float>(window->getHeight());
                    if (auto* chunks = engine_ ? engine_->getChunkManager() : nullptr)
                        ctx.occupied = [chunks](const glm::vec3& point) {{
                            return chunks->occupiedMicro(glm::ivec3(glm::floor(point * 9.0f)));
                        }};
                    Phyxel::Core::HostActions::CameraPose pose;
                    nlohmann::json report;
                    std::string err;
                    const bool ok = Phyxel::Core::HostActions::resolveCameraPose(a, ctx, &pose, &report, &err);
                    if (!report.is_null()) {{
                        report["success"] = true;
                        report["source"] = tid;
                        lastCameraValidation_ = report;
                    }}
                    if (!ok) {{
                        {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                    }} else {{
                        setDetachedCamera(true, pose.position, pose.yaw, pose.pitch, pose.perspective,
                                          pose.fov, pose.orthoHalfHeight);
                        LOG_INFO("{class_name}", "Authored camera pose applied (trigger '{{}}')", tid);
                    }}
                }} else if (type == "release_camera") {{
                    setDetachedCamera(false);
                    LOG_INFO("{class_name}", "Authored camera released (trigger '{{}}')", tid);
                }} else if (type == "set_player_position" || type == "seat_player" ||
                           type == "set_npc_position" || type == "move_npc" || type == "equip_npc_item" ||
                           type == "unequip_npc_item") {{
                    // Shared with the editor (Core::HostActions): one implementation, one failure report.
                    //   set_player_position {{position, yaw?}} / seat_player {{position, floor_y?, yaw?}}
                    //   set_npc_position {{name, position, yaw?, suspend_behavior?}}
                    //   equip_npc_item {{name, item, instance_uuid?}} / unequip_npc_item {{name}}
                    if (type == "set_player_position" || type == "seat_player") clickToMove_.cancel();
                    std::string err;
                    auto* npcs = npcManager_.get();
                    const bool ok =
                        type == "set_player_position" ? Phyxel::Core::HostActions::setPlayerPosition(a, playerCharacter_, &err)
                        : type == "seat_player"       ? Phyxel::Core::HostActions::seatPlayer(a, playerCharacter_, &err)
                        : (type == "set_npc_position" || type == "move_npc") ? Phyxel::Core::HostActions::setNpcPosition(a, npcs, &err)
                        : type == "equip_npc_item"    ? Phyxel::Core::HostActions::equipNpcItem(a, npcs, &err)
                                                      : Phyxel::Core::HostActions::unequipNpcItem(a, npcs, &err);
                    if (!ok) {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                    else LOG_INFO("{class_name}", "{{}} done (trigger '{{}}')", type, tid);
                }} else if (type == "play_semantic_pose") {{
                    // Rig-independent story pose. The resolver selects an FSM
                    // state or the first available clip fallback and preserves
                    // held-item grip factors, so weapon_ready composes the
                    // authored upper-body carry layer over locomotion/idle.
                    std::string actorId = a.value("actor", a.value("name", "player"));
                    const std::string semantic = a.value("semantic", a.value("pose", ""));
                    Phyxel::Scene::NPCEntity* npc = nullptr;
                    Phyxel::Scene::AnimatedVoxelCharacter* character = nullptr;
                    if (actorId == "player") {{
                        character = playerCharacter_;
                    }} else {{
                        std::string name = actorId;
                        if (name.rfind("npc_", 0) == 0) name.erase(0, 4);
                        npc = npcManager_ ? npcManager_->getNPC(name) : nullptr;
                        character = npc ? npc->getAnimatedCharacter() : nullptr;
                        actorId = "npc_" + name;
                    }}
                    if (!character || semantic.empty()) {{
                        LOG_WARN("{class_name}", "play_semantic_pose: invalid actor/semantic '{{}}'/'{{}}'", actorId, semantic);
                    }} else {{
                        if (auto previous = semanticPoseHandles_.find(actorId);
                            previous != semanticPoseHandles_.end()) {{
                            semanticAnimations_.exit(previous->second, *character, true);
                            semanticPoseHandles_.erase(previous);
                        }}
                        if (npc) {{
                            // Replacing one semantic pose with another keeps the
                            // suspension state from before the first pose. Otherwise
                            // the replacement observes our own suspension and an exit
                            // can leave an originally autonomous NPC frozen forever.
                            semanticPosePreviousSuspension_.try_emplace(
                                actorId, npc->isBehaviorSuspended());
                            if (a.value("own_behavior", true)) npc->setBehaviorSuspended(true);
                        }}
                        character->setMoveVelocity(glm::vec3(0.0f));
                        character->setControlInput(0.0f, 0.0f, 0.0f);
                        auto handle = semanticAnimations_.apply(semantic, *character);
                        if (!handle.valid) {{
                            if (npc) npc->setBehaviorSuspended(semanticPosePreviousSuspension_[actorId]);
                            semanticPosePreviousSuspension_.erase(actorId);
                            LOG_WARN("{class_name}", "semantic pose '{{}}' cannot resolve for '{{}}'", semantic, actorId);
                        }} else {{
                            semanticPoseHandles_[actorId] = std::move(handle);
                            const auto resolved = semanticAnimations_.resolve(semantic, *character);
                            LOG_INFO("{class_name}", "Semantic pose '{{}}' -> actor='{{}}' clip='{{}}' state={{}}",
                                     semantic, actorId, resolved.clip,
                                     character->stateToString(resolved.state));
                        }}
                    }}
                }} else if (type == "exit_semantic_pose") {{
                    std::string actorId = a.value("actor", a.value("name", "player"));
                    Phyxel::Scene::NPCEntity* npc = nullptr;
                    Phyxel::Scene::AnimatedVoxelCharacter* character = nullptr;
                    if (actorId == "player") character = playerCharacter_;
                    else {{
                        std::string name = actorId;
                        if (name.rfind("npc_", 0) == 0) name.erase(0, 4);
                        npc = npcManager_ ? npcManager_->getNPC(name) : nullptr;
                        character = npc ? npc->getAnimatedCharacter() : nullptr;
                        actorId = "npc_" + name;
                    }}
                    auto handle = semanticPoseHandles_.find(actorId);
                    if (character && handle != semanticPoseHandles_.end()) {{
                        semanticAnimations_.exit(handle->second, *character,
                            a.value("restore_previous", false));
                        semanticPoseHandles_.erase(handle);
                        if (npc) {{
                            auto suspended = semanticPosePreviousSuspension_.find(actorId);
                            npc->setBehaviorSuspended(suspended != semanticPosePreviousSuspension_.end()
                                ? suspended->second : false);
                        }}
                        semanticPosePreviousSuspension_.erase(actorId);
                    }}
                }} else if (type == "set_player_pinned") {{
                    std::string err;
                    nlohmann::json data;
                    if (Phyxel::Core::HostActions::setPlayerPinned(a, playerCharacter_, &data, &err))
                        triggers_.onEvent("player_pinned", data);
                    else {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "set_npc_pinned") {{
                    std::string err;
                    nlohmann::json data;
                    if (Phyxel::Core::HostActions::setNpcPinned(a, npcManager_.get(), &data, &err))
                        triggers_.onEvent("npc_pinned", data);
                    else {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "set_npc_active") {{
                    std::string err, ev;
                    nlohmann::json data;
                    auto spawnOne = [this](const nlohmann::json& def, std::string* why) {{
                        const auto r = Phyxel::Core::GameDefinitionLoader::load(
                            {{{{"npcs", nlohmann::json::array({{def}})}}}}, gameSubsystems_);
                        if (!r.success && why) *why = r.error;
                        return r.success;
                    }};
                    if (Phyxel::Core::HostActions::setNpcActive(a, npcManager_.get(), spawnOne, &ev, &data, &err))
                        triggers_.onEvent(ev, data);
                    else {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "play_player_animation" || type == "play_npc_animation" ||
                           type == "set_npc_dead" || type == "spawn_npc" || type == "remove_npc" ||
                           type == "look_npc" || type == "look_npc_at" || type == "turn_npc_head") {{
                    // Shared with the editor (Core::HostActions):
                    //   play_player_animation {{clip}} / play_npc_animation {{name, clip, suspend_behavior?}}
                    //   set_npc_dead {{name, backward?}} / spawn_npc {{name, position, anim_file?, appearance?, yaw?}}
                    //   remove_npc {{name}}
                    if (type == "play_player_animation") clickToMove_.cancel();
                    std::string err;
                    auto* npcs = npcManager_.get();
                    const bool ok =
                        type == "play_player_animation" ? Phyxel::Core::HostActions::playPlayerAnimation(a, playerCharacter_, &err)
                        : type == "play_npc_animation"  ? Phyxel::Core::HostActions::playNpcAnimation(a, npcs, &err)
                        : (type == "look_npc" || type == "look_npc_at" || type == "turn_npc_head")
                                                        ? Phyxel::Core::HostActions::lookNpc(a, npcs, &err)
                        : type == "set_npc_dead"        ? Phyxel::Core::HostActions::setNpcDead(a, npcs, &err)
                        : type == "spawn_npc"           ? Phyxel::Core::HostActions::spawnNpc(a, npcs, &err)
                                                        : Phyxel::Core::HostActions::removeNpc(a, npcs, &err);
                    if (!ok) {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                    else LOG_INFO("{class_name}", "{{}} done (trigger '{{}}')", type, tid);
                }} else if (type == "ragdoll" || type == "ragdoll_recover" || type == "set_ragdoll") {{
                    // Physics ragdolls, shared with the editor (Core::HostActions::ragdollAction).
                    std::string err;
                    nlohmann::json data;
                    if (!Phyxel::Core::HostActions::ragdollAction(a, npcManager_.get(), playerCharacter_, &data, &err)) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }} else if (type != "set_ragdoll") {{
                        data["trigger"] = tid;
                        triggers_.onEvent(type == "ragdoll" ? "ragdolled" : "ragdoll_recovered", data);
                    }}
                }} else if (type == "show_menu" || type == "hide_menu") {{
                    // A project menu opened / closed by a story beat, shared with the editor (HostActions::menuAction).
                    std::string err, evt;
                    nlohmann::json data;
                    if (!Phyxel::Core::HostActions::menuAction(a, renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr,
                                                               &evt, &data, &err)) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }} else {{
                        triggers_.onEvent(evt, data);
                    }}
                }} else if (Phyxel::Core::HostActions::isPartyAction(type)) {{
                    // Party membership, shared with the editor (core/HostActions.h partyAction):
                    // add_party_member (alias join_party) / remove_party_member (leave_party) / set_party_leader.
                    // Members persist in rpgParty_; on every world-scene load the shell respawns absent members
                    // near the player, and start_combat auto-enlists them on the player's side.
                    std::string err, evt;
                    nlohmann::json data;
                    if (!Phyxel::Core::HostActions::partyAction(a, &rpgParty_,
                            playerSheet_.totalLevel() > 0 ? playerSheet_.totalLevel() : 1, &evt, &data, &err)) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }} else {{
                        LOG_INFO("{class_name}", "{{}}: {{}}", evt, data.dump());
                        triggers_.onEvent(evt, data);
                    }}
                }} else if (type == "start_combat") {{
                    // Authored encounter, built by the code shared with the editor
                    // (Core::HostActions::buildEncounter): {{"type":"start_combat","participants":
                    //   [{{"entity_id":"player","player_side":true}},
                    //    {{"entity_id":"npc_Rat","initiative_bonus":2}}]}}
                    // Living party members enlist on the player's side; the dead and the missing are dropped
                    // (a region that re-fires over a battlefield lists corpses); no living enemy = no fight.
                    std::vector<std::string> allies;
                    for (const auto& m : rpgParty_.getMembers())
                        if (m.isAlive) allies.push_back(m.entityId);
                    std::vector<Phyxel::Core::CombatDirector::Combatant> combatants;
                    std::string err;
                    if (combatDirector_.inCombat()) {{
                        // The region fired while a fight is already running: never restart it (G-137).
                        LOG_INFO("{class_name}", "start_combat (trigger '{{}}') skipped: already in combat", tid);
                    }} else if (!Phyxel::Core::HostActions::buildEncounter(a, entityRegistry_.get(), allies,
                                                                            &combatants, &err)) {{
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}') - skipped", err, tid);
                    }} else {{
                        beginEncounterWith(std::move(combatants), "trigger '" + tid + "'",
                                           a.value("encounter_id", tid));
                    }}
                }} else if (type == "show_subtitle" || type == "clear_subtitle") {{
                    // Timed captions (core/Subtitles.h), shared with the editor.
                    std::string err;
                    if (type == "clear_subtitle") subtitles_.clear();
                    else if (!subtitles_.show(a, &err)) {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                }} else if (type == "play_video" || type == "stop_video") {{
                    // Full-screen movies (core/VideoPlayback.h), shared with the editor.
                    std::string err;
                    const bool ok = type == "play_video" ? video_.play(a, &err)
                                                         : (video_.stop() ? true : (err = "stop_video: no video playing", false));
                    if (!ok) {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                }} else if (type == "set_spawn_point" || type == "respawn_player") {{
                    // Where a dead player comes back (shared parsing with the editor). respawn_player revives the
                    // player at the point and leaves the game-over screen.
                    std::string err;
                    glm::vec3 p = spawnPoint_;
                    const bool hasPoint = a.contains("position") || a.contains("x");
                    bool ok = true;
                    if (type == "set_spawn_point" || hasPoint) ok = Phyxel::Core::HostActions::parseSpawnPoint(a, p, &err);
                    if (ok) spawnPoint_ = p;
                    if (ok && type == "respawn_player") {{
                        ok = Phyxel::Core::HostActions::revivePlayerAt(playerCharacter_, spawnPoint_, &err);
                        if (ok && screen_.getState() == Phyxel::UI::ScreenState::GameOver) {{
                            screen_.setState(Phyxel::UI::ScreenState::Playing);
                            if (engine_) updateCursorMode(*engine_);
                        }}
                    }}
                    if (!ok) {{
                        if (err.rfind(type, 0) != 0) err = type + ": " + err;
                        LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                        triggers_.reportActionFailure(type, tid, err);
                    }}
                }} else if (type == "walk_npc_to" || type == "stop_npc_walk") {{
                    // Finite NPC move orders (core/NpcMoveOrders.h), shared with the editor.
                    std::string err;
                    const std::string key = a.value("id", a.value("npc", std::string()));
                    const bool ok = type == "walk_npc_to"
                        ? npcMoves_.start(a, npcManager_.get(), entityRegistry_.get(), &err)
                        : (npcMoves_.stop(key, npcManager_.get()) ? true : (err = "stop_npc_walk: no move order '" + key + "'", false));
                    if (!ok) {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                }} else if (type == "move_along_path" || type == "stop_path" || type == "take_seat" || type == "leave_seat" ||
                           type == "play_camera_track" || type == "pause_path" || type == "resume_path") {{
                    // Timed routes and seats (core/PathMotion.h), shared with the editor.
                    std::string err;
                    nlohmann::json track;
                    const std::string pid = a.value("id", a.value("path", std::string()));
                    std::vector<std::string> changedPaths;
                    if (type == "pause_path" || type == "resume_path") {{
                        changedPaths = pathMotion_.setPaused(pid, type == "pause_path");
                        if (type == "pause_path" && pathMotion_.drivesCamera(changedPaths)) setDetachedCamera(false);
                    }}
                    const bool ok = (type == "pause_path" || type == "resume_path")
                            ? (!changedPaths.empty() || (err = type + ": no running path '" + pid + "' to change", false))
                        : type == "play_camera_track"
                            ? (Phyxel::Core::cameraTrackToPath(a, &track, &err) && pathMotion_.start(track, &err))
                        : type == "move_along_path" ? pathMotion_.start(a, &err)
                        : type == "take_seat"                 ? pathMotion_.takeSeat(a, &err)
                        : type == "leave_seat"                ? pathMotion_.leaveSeat(a, &err)
                        : (pathMotion_.stop(pid) ? true : (err = "stop_path: no running path '" + pid + "'", false));
                    if (!ok) {{ LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid); triggers_.reportActionFailure(type, tid, err); }}
                }} else {{
                    static const std::vector<std::string> kKnown = {{"add_objective", "add_party_member", "join_party", "remove_party_member", "leave_party", "set_party_leader", "play_camera_track", "show_tutorial", "show_menu", "hide_menu", "cancel_cinematic", "cinematic_event", "clear_subtitle", "close_door", "set_ambient_vfx", "set_locale", "complete_objective", "equip_item", "equip_npc_item", "exit_semantic_pose", "fail_objective", "give_item", "hide_objective", "join_party", "leave_seat", "lock_door", "long_rest", "look_npc", "look_npc_at", "move_along_path", "move_npc", "open_door", "play_npc_animation", "play_player_animation", "play_semantic_pose", "play_sound", "play_video", "quit_game", "ragdoll", "ragdoll_recover", "release_camera", "remove_item", "remove_npc", "respawn_player", "reveal_objective", "remove_objective", "save_game", "load_slot", "rebind", "auto_pause_event", "seat_player", "set_ambient_emitter", "set_ambient_emitter_active", "set_camera_pose", "set_fixture_enabled", "set_nameplates_visible", "set_npc_active", "set_npc_behavior", "set_npc_dead", "set_npc_position", "set_player_position", "set_ragdoll", "set_spawn_point", "set_story_variable", "set_world_overlays_visible", "show_credits", "show_equipment", "show_game_over", "show_narrative", "set_character_preview", "show_party_selection", "show_subtitle", "show_victory", "spawn_effect", "spawn_npc", "start_cinematic", "start_combat", "start_dialogue", "stop_npc_walk", "stop_path", "stop_video", "take_seat", "toggle_door", "transition_scene", "turn_npc_head", "unequip_npc_item", "unlock_door", "walk_npc_to"}};
                    const std::string err = Phyxel::Core::HostActions::unknownActionError(type, kKnown);
                    LOG_WARN("{class_name}", "{{}} (trigger '{{}}')", err, tid);
                    triggers_.reportActionFailure(type, tid, err);
                }}
            }});

            // move_along_path: one pose -> one target, through the action each kind already has (as the editor).
            pathMotion_.setApply([this](const Phyxel::Core::PathTarget& t, const Phyxel::Core::PathPose& p,
                                        std::string* err) -> bool {{
                const nlohmann::json pos = {{{{"x", p.position.x}}, {{"y", p.position.y}}, {{"z", p.position.z}}}};
                if (t.kind == "camera") {{
                    setDetachedCamera(true, p.position, p.yaw, p.pitch, true, p.fov, -1.0f);
                    return true;
                }}
                if (t.kind == "prop")
                    return (kinematicVoxelManager_ &&
                            Phyxel::Core::setPropPose(*kinematicVoxelManager_, t.name, p.position, p.yaw)) ||
                           (*err = "no prop '" + t.name + "' in the game.json props", false);
                if (t.kind == "npc")
                    return Phyxel::Core::HostActions::setNpcPosition(
                        {{{{"name", t.name}}, {{"position", pos}}, {{"yaw", p.yaw}}, {{"suspend_behavior", true}},
                         {{"path_hold", true}}}},
                        npcManager_.get(), err);
                if (t.kind == "player")
                    return Phyxel::Core::HostActions::setPlayerPosition({{{{"position", pos}}, {{"yaw", p.yaw}}}},
                                                                        playerCharacter_, err);
                return (*err = "unknown target kind '" + t.kind + "'", false);
            }});
            pathMotion_.setPropPose([this](const std::string& prop, glm::vec3* pos, float* yaw) {{
                return kinematicVoxelManager_ && Phyxel::Core::getPropPose(*kinematicVoxelManager_, prop, pos, yaw);
            }});
            pathMotion_.setRunActions([this](const nlohmann::json& actions, const std::string& source) {{
                for (const auto& action : actions) triggers_.executeHostAction(action, source);
            }});
            npcMoves_.setRunActions([this](const nlohmann::json& actions, const std::string& source) {{
                for (const auto& action : actions) triggers_.executeHostAction(action, source);
            }});
            npcMoves_.setEmit([this](const std::string& type, const nlohmann::json& data) {{
                triggers_.onEvent(type, data);
                if (type == "npc_move_failed") LOG_WARN("{class_name}", "{{}}", data.dump());
            }});
            subtitles_.setEmit([this](const std::string& type, const nlohmann::json& data) {{
                triggers_.onEvent(type, data);
            }});
            video_.setEmit([this](const std::string& type, const nlohmann::json& data) {{
                triggers_.onEvent(type, data);
            }});
            video_.setRunActions([this](const nlohmann::json& actions, const std::string& source) {{
                for (const auto& a : actions) triggers_.executeHostAction(a, source);
            }});
            video_.setAudio(
                [this](const float* pcm, int frames, int rate, float volume) {{
                    auto* audio = engine_ ? engine_->getAudioSystem() : nullptr;
                    if (!audio) return;
                    if (videoStream_ < 0 || videoStreamRate_ != rate) {{
                        if (videoStream_ >= 0) audio->closeStream(videoStream_);
                        videoStream_ = audio->openStream(rate, 2, Phyxel::Core::AudioChannel::Movie, volume);
                        videoStreamRate_ = rate;
                    }}
                    if (videoStream_ >= 0) audio->pushStream(videoStream_, pcm, static_cast<size_t>(frames));
                }},
                [this] {{
                    auto* audio = engine_ ? engine_->getAudioSystem() : nullptr;
                    if (audio && videoStream_ >= 0) audio->closeStream(videoStream_);
                    videoStream_ = -1;
                    videoStreamRate_ = 0;
                }});
            pathMotion_.setEmit([this](const std::string& type, const nlohmann::json& data) {{
                triggers_.onEvent(type, data);
                if (type == "path_failed") LOG_WARN("{class_name}", "{{}}", data.dump());
            }});

            triggers_.setEventObserver([this](const std::string& type,
                                               const nlohmann::json& data) {{
                cinematicTimeline_.onEvent(type, data);
            }});
            cinematicTimeline_.setActionExecutor(
                [this](const nlohmann::json& action, const std::string& source) {{
                    triggers_.executeHostAction(action, source);
                }});
            cinematicTimeline_.setAnimationCompleteProvider([this](const std::string& actorId) {{
                Phyxel::Scene::AnimatedVoxelCharacter* character = nullptr;
                if (actorId == "player") character = playerCharacter_;
                else {{
                    std::string name = actorId;
                    if (name.rfind("npc_", 0) == 0) name.erase(0, 4);
                    auto* npc = npcManager_ ? npcManager_->getNPC(name) : nullptr;
                    character = npc ? npc->getAnimatedCharacter() : nullptr;
                }}
                if (!character) return false;
                if (character->isPreviewAnimationComplete()) return true;
                return character->getAnimationState() ==
                           Phyxel::Scene::AnimatedCharacterState::Death &&
                       character->getAnimationDuration() > 0.0f &&
                       character->getAnimTime() >= character->getAnimationDuration() - 0.02f;
            }});
            cinematicTimeline_.setConditionProvider([this](const std::string& name) {{
                if (!storyEngine_ || name.empty()) return false;
                const auto* value = storyEngine_->getWorldState().getVariable(name);
                if (!value) return false;
                return std::visit([](const auto& raw) {{
                    using T = std::decay_t<decltype(raw)>;
                    if constexpr (std::is_same_v<T, bool>) return raw;
                    else if constexpr (std::is_arithmetic_v<T>) return raw != 0;
                    else return !raw.empty();
                }}, value->value);
            }});

            // Start on the intro/splash screen (continues to the main menu), cursor free.
            // If the game's START scene is a menu scene, the SceneManager menu drives
            // instead (menuSceneActive_ is set in loadGameDefinition's callbacks) and
            // this shell stays hidden underneath — no double menus. If the start scene
            // is a WORLD scene (direct boot), onSceneReady already set Playing during
            // the load above — don't stomp it back to Intro.
            if (!Phyxel::UI::isGameRunning(screen_.getState())) {{
                screen_.setState(Phyxel::UI::ScreenState::Intro);
            }}
            updateCursorMode(engine);

            LOG_INFO("{class_name}", "Game initialized");
            return true;
        }}

        void {class_name}::loadSceneWorldCollections(const nlohmann::json& def) {{
            // Everything a world owns, from a multi-scene WORLD scene's definition: replaced, never doubled,
            // on every scene change (the root game.json path loads the same keys in loadGameDefinition).
            if (renderCoordinator_) {{
                for (const auto& w : renderCoordinator_->applyRenderSettings(def.value("render", nlohmann::json())))
                    LOG_WARN("{class_name}", "render: {{}}", w);
                std::string lightError;
                Phyxel::Graphics::SceneLights::apply(def.value("lights", nlohmann::json::array()),
                                                     renderCoordinator_->getLightManager(), &lightError);
                if (!lightError.empty()) LOG_WARN("{class_name}", "scene lights: {{}}", lightError);
            }}
            if (placedObjects_) worldFixtures_.load(def.value("fixtures", nlohmann::json()), *placedObjects_);
            if (auto* em = engine_ ? engine_->getAmbientEmitters() : nullptr) {{
                const std::string err = em->load(def.value("ambient_emitters", nlohmann::json()));
                if (!err.empty()) LOG_ERROR("{class_name}", "scene ambient_emitters not loaded: {{}}", err);
            }}
            if (auto* av = engine_ ? engine_->getAmbientVfx() : nullptr) {{
                if (renderCoordinator_)
                    av->bindRenderer(renderCoordinator_->getVfxSystem(), &renderCoordinator_->getLightManager());
                const std::string err = av->load(def.value("ambient_vfx", nlohmann::json()));
                if (!err.empty()) LOG_ERROR("{class_name}", "scene ambient_vfx not loaded: {{}}", err);
            }}
            if (placedObjects_) {{
                for (const auto& id : lootContainers_.containerIds())
                    if (const auto* st = lootContainers_.get(id); st && !st->objectId.empty())
                        placedObjects_->remove(st->objectId);
                lootContainers_.clear();
                if (def.contains("containers") && def["containers"].is_array()) {{
                    const int loaded = lootContainers_.loadDefinitions(def["containers"], *placedObjects_);
                    LOG_INFO("{class_name}", "Scene loaded {{}} of {{}} world container(s)", loaded, def["containers"].size());
                }}
            }}
        }}

        bool {class_name}::loadGameDefinition(Phyxel::Core::EngineRuntime& engine) {{
            if (!std::filesystem::exists("game.json")) return false;

            std::ifstream f("game.json");
            if (!f.is_open()) return false;

            try {{
                nlohmann::json gameDef = nlohmann::json::parse(f);
                cinematicDefinitions_ = gameDef.value("cinematics", nlohmann::json::object());
                if (gameDef.contains("settingDefaults") && gameDef["settingDefaults"].is_object())
                    settingDefaults_ = gameDef["settingDefaults"];
                if (gameDef.contains("animationSemantics")) {{
                    std::vector<std::string> semanticErrors;
                    const int loaded = semanticAnimations_.loadFromJson(
                        gameDef["animationSemantics"], &semanticErrors);
                    LOG_INFO("{class_name}", "Loaded {{}} semantic animation definition(s)", loaded);
                    for (const auto& error : semanticErrors)
                        LOG_WARN("{class_name}", "animationSemantics: {{}}", error);
                }}
                // Scene manifests expose camera settings through their active
                // Scene record. A root-only game has no such record, so give
                // GameShell its root camera block explicitly (G-184).
                setRootCameraDefinition(gameDef.value("camera", nlohmann::json::object()));

                // G-181: warm the .anim parse cache off-thread while the intro / main menu is
                // up. The first character spawn (the first world scene) otherwise pays the
                // whole parse on the main thread - humanoid.anim, 138 clips, 1.3-1.4 s on the
                // shipped exe. The editor has done this since its boot (Application.cpp);
                // the shipped shell had not. Exact path strings, so the cache keys match.
                {{
                    std::vector<std::string> rigs{{"resources/animated_characters/humanoid.anim"}};
                    std::function<void(const nlohmann::json&)> collect = [&](const nlohmann::json& n) {{
                        if (n.is_object()) {{ for (const auto& [k, v] : n.items()) collect(v); }}
                        else if (n.is_array()) {{ for (const auto& v : n) collect(v); }}
                        else if (n.is_string()) {{
                            const std::string sv = n.get<std::string>();
                            if (sv.size() > 5 && sv.compare(sv.size() - 5, 5, ".anim") == 0 &&
                                std::find(rigs.begin(), rigs.end(), sv) == rigs.end()) rigs.push_back(sv);
                        }}
                    }};
                    collect(gameDef);
                    if (animWarmThread_.joinable()) animWarmThread_.join();
                    animWarmThread_ = std::thread([rigs]() {{
                        for (const auto& r : rigs) Phyxel::AnimationSystem::prewarm(r);
                    }});
                    LOG_INFO("{class_name}", "Warming {{}} .anim rig(s) in the background", rigs.size());
                }}

                // Did the author pick a camera mode anywhere? If so, never stomp it
                // with the default ThirdPerson below — GameDefinitionLoader applies
                // the authored mode (first_person/third_person/free) at each load.
                auto cameraHasMode = [](const nlohmann::json& def) {{
                    return def.contains("camera") && def["camera"].contains("mode");
                }};
                authoredCameraMode_ = cameraHasMode(gameDef);
                if (gameDef.contains("scenes")) {{
                    for (const auto& sc : gameDef["scenes"]) {{
                        if (cameraHasMode(sc.value("definition", nlohmann::json::object())))
                            authoredCameraMode_ = true;
                    }}
                }}

                // GPU debris (DebrisInteractionPlan Phase 5): "debris": {{"enabled": true,
                // "spellsBreakVoxels": true}}. Both default true - breaks, blasts and spells
                // make physical debris in the shipped game exactly as in the editor.
                if (gameDef.contains("debris") && gameDef["debris"].is_object()) {{
                    debrisConfig_.enabled = gameDef["debris"].value("enabled", true);
                    debrisSpellsBreak_    = gameDef["debris"].value("spellsBreakVoxels", true);
                }}

                // Top-level "objectives" array -> the quest log. Authorable in
                // game.json (the editor only gets objectives via MCP at runtime;
                // a shipped game needs them in the definition):
                //   "objectives": [{{"id":"main_quest","title":"...","description":"...",
                //                   "category":"main","priority":0,"hidden":false}}]
                // G-116: "intro": {{"title": "...", "text": ["paragraph", ...], "button": "Begin"}} -
                // a blocking story card before the first scene of every run. The card's text
                // scrolls (wheel, Up/Down/PageUp/PageDown), so it has no length limit.
                if (gameDef.contains("intro") && gameDef["intro"].is_object()) {{
                    introCard_ = gameDef["intro"];
                    size_t chars = 0;
                    if (introCard_.contains("text") && introCard_["text"].is_array()) {{
                        for (const auto& p : introCard_["text"]) if (p.is_string()) chars += p.get<std::string>().size();
                    }} else if (introCard_.contains("text") && introCard_["text"].is_string()) {{
                        chars = introCard_["text"].get<std::string>().size();
                    }}
                    LOG_INFO("{class_name}", "Intro card authored: '{{}}' ({{}} characters)", introCard_.value("title", ""), chars);
                }}
                if (gameDef.contains("objectives") && gameDef["objectives"].is_array()) {{
                    initialObjectives_ = gameDef["objectives"];
                    for (const auto& o : gameDef["objectives"]) {{
                        objectiveTracker_.addObjective(
                            o.value("id", ""), o.value("title", ""),
                            o.value("description", ""), o.value("category", "main"),
                            o.value("priority", 0), o.value("hidden", false));
                    }}
                    LOG_INFO("{class_name}", "Loaded {{}} objective(s) from game.json",
                             gameDef["objectives"].size());
                }}

                // "lose": {{"auto_game_over": true}} — player death shows the game-over
                // screen (default). Set false to script the lose path yourself with a
                // player_died trigger (respawn, cutscene, …). (G-38)
                if (gameDef.contains("lose") && gameDef["lose"].is_object())
                    loseAutoGameOver_ = gameDef["lose"].value("auto_game_over", true);
                // player.deathPolicy (EndarSpire2 2027-01-02, editor parity): "game_over" | "script" (a player_died
                // trigger decides) | "respawn" (revive at the spawn point after player.respawnDelay).
                if (gameDef.contains("player") && gameDef["player"].is_object()) {{
                    const auto& pl = gameDef["player"];
                    if (pl.contains("deathPolicy") && pl["deathPolicy"].is_string()) {{
                        const std::string pol = pl["deathPolicy"].get<std::string>();
                        loseAutoGameOver_ = pol == "game_over";
                        deathRespawn_ = pol == "respawn";
                    }}
                    if (pl.contains("respawnDelay") && pl["respawnDelay"].is_number())
                        respawnDelay_ = std::max(0.0f, pl["respawnDelay"].get<float>());
                }}

                // "controls": {{"clickToMove": bool}} — WoW leaves click-to-move OFF by default
                // (left click selects, right click interacts); BG3-style games turn it on.
                if (gameDef.contains("controls") && gameDef["controls"].is_object()) {{
                    clickToMoveEnabled_ = gameDef["controls"].value("clickToMove", false);
                    LOG_INFO("{class_name}", "Controls: clickToMove={{}}", clickToMoveEnabled_ ? "on" : "off");
                }}
                if (gameDef.contains("player") && gameDef["player"].is_object()) {{
                    playerWeaponId_ = gameDef["player"].value("weapon", "");
                    initialPlayerWeaponId_ = playerWeaponId_;
                    if (!playerWeaponId_.empty())
                        LOG_INFO("{class_name}", "Player weapon: {{}}", playerWeaponId_);
                }}
                // Authored controllable companions join the reusable party
                // command roster without requiring a dialogue-side join action.
                // IDs follow GameDefinitionLoader's npc_<name> convention unless
                // a definition explicitly supplies entity_id.
                if (gameDef.contains("npcs") && gameDef["npcs"].is_array()) {{
                    for (const auto& npc : gameDef["npcs"]) {{
                        if (!npc.value("controllable", npc.value("partyMember", false))) continue;
                        const std::string name = npc.value("name", "");
                        if (name.empty()) continue;
                        const std::string id = npc.value("entity_id", "npc_" + name);
                        rpgParty_.addMember(id, name, std::max(1, playerSheet_.totalLevel()));
                        rpgParty_.setControllable(id, true);
                        partyCommands_.setAiPolicy(id,
                            Phyxel::Core::PartyCommandController::aiPolicyFromName(
                                npc.value("aiPolicy", "manual")));
                    }}
                }}
                // game.json "items": the project's own item definitions, registered before the containers
                // use their stack sizes (shared with the editor).
                Phyxel::Core::ItemRegistry::instance().applyProjectItems(
                    gameDef.value("items", nlohmann::json()));
                // "holdAcquiredItems": false keeps looted items out of the empty selected slot (not held).
                Phyxel::Core::Inventory::setHoldAcquiredItems(gameDef.value("holdAcquiredItems", true));
                worldFixtures_.load(gameDef.value("fixtures", nlohmann::json()), *placedObjects_);
                if (auto* em = engine_ ? engine_->getAmbientEmitters() : nullptr) {{   // game.json "ambient_emitters" (editor parity)
                    const std::string err = em->load(gameDef.value("ambient_emitters", nlohmann::json()));
                    if (!err.empty()) LOG_ERROR("Game", "game.json ambient_emitters not loaded: {{}}", err);
                }}
                if (auto* av = engine_ ? engine_->getAmbientVfx() : nullptr) {{   // game.json "ambient_vfx" (editor parity)
                    if (renderCoordinator_)
                        av->bindRenderer(renderCoordinator_->getVfxSystem(), &renderCoordinator_->getLightManager());
                    const std::string err = av->load(gameDef.value("ambient_vfx", nlohmann::json()));
                    if (!err.empty()) LOG_ERROR("Game", "game.json ambient_vfx not loaded: {{}}", err);
                }}
                if (gameDef.contains("containers") && gameDef["containers"].is_array()) {{
                    const int loaded = lootContainers_.loadDefinitions(
                        gameDef["containers"], *placedObjects_);
                    LOG_INFO("{class_name}", "Loaded {{}} persistent loot container(s)", loaded);
                }}
                // "combat": {{"mode": "turn_based"|"real_time"}} — the per-game
                // ruleset (mirrors the editor's combat.mode application).
                if (gameDef.contains("combat") && gameDef["combat"].is_object()) {{
                    const std::string mode = gameDef["combat"].value("mode", "real_time");
                    combatDirector_.setMode(Phyxel::Core::combatModeFromString(mode));
                    // "camera": optional rig used while an encounter runs. A
                    // turn-based game defaults to the tactical overhead view;
                    // a real-time game keeps its scene camera unless it opts in.
                    // Any registered rig name: overhead, isometric, third_person...
                    combatCameraRig_ = gameDef["combat"].value(
                        "camera", mode == "turn_based" ? "overhead" : "");
                    // A turn-based ruleset is POINTER-driven (BG3): the cursor stays free
                    // during play, LMB clicks the world (move / interact / target) and
                    // never swings; the camera orbits on RMB-drag as before.
                    pointerMode_ = (mode == "turn_based");
                    realTimePlayerCombat_.setReachFeet(
                        gameDef["combat"].value("player_reach_feet", 5.0f));
                    realTimePlayerCombat_.setAttackBonus(
                        gameDef["combat"].value("player_attack_bonus", 20));
                    realTimePlayerCombat_.setDamageDice(
                        gameDef["combat"].value("player_damage", std::string("1d6+2")));
                    realTimePlayerCombat_.setMaxQueuedActions(static_cast<size_t>(
                        std::max(1, gameDef["combat"].value("max_player_queue", 4))));
                    partyCommands_.setMaxQueuedActions(static_cast<size_t>(
                        std::max(1, gameDef["combat"].value("max_player_queue", 4))));
                    {{
                        std::string roundError;
                        partyCommands_.setRoundOptions(
                            Phyxel::Core::PartyCommandController::roundOptionsFromJson(gameDef["combat"], &roundError));
                        if (!roundError.empty()) LOG_WARN("{class_name}", "game.json: {{}}", roundError);
                        // The player's own auto-pause choices ("autoPause.<rule>" options) override game.json.
                        Phyxel::Core::GameSettings saved;
                        Phyxel::Core::GameSettings::loadFromFile("settings.json", saved);
                        for (const auto& [k, v] : saved.custom)
                            if (k.rfind("autoPause.", 0) == 0) partyCommands_.setAutoPauseRule(k.substr(10), v > 0.5f);
                    }}
                    LOG_INFO("{class_name}", "Combat mode: {{}} (camera: {{}})", mode, combatCameraRig_);
                    // AI decision log -> its own JSONL file, separate from the
                    // engine log. Off with {{"combat": {{"decision_log": false}}}}.
                    if (gameDef["combat"].value("decision_log", true)) {{
                        Phyxel::Core::CombatLog::instance().setFile("combat_log.jsonl");
                        LOG_INFO("{class_name}", "AI decision log: combat_log.jsonl "
                                 "(also GET-able via POST /api/rpg/combat/log)");
                    }} else {{
                        Phyxel::Core::CombatLog::instance().setEnabled(false);
                    }}
                }}

                // "progression": {{"class","race","kill_xp","objective_xp"}} — the
                // player levels a real CharacterSheet through
                // CharacterProgression::awardXP. Class data comes from the SAME
                // resources/classes/*.json the editor uses (packaged with the game).
                if (gameDef.contains("progression") && gameDef["progression"].is_object()) {{
                    const auto& prog = gameDef["progression"];
                    namespace fs = std::filesystem;
                    if (fs::exists("resources/classes"))
                        for (const auto& f : fs::directory_iterator("resources/classes"))
                            if (f.path().extension() == ".json")
                                Phyxel::Core::ClassRegistry::instance().loadFromFile(f.path().string());
                    playerSheet_.name   = "player";
                    playerSheet_.raceId = prog.value("race", "human");
                    Phyxel::Core::ClassLevel cl;
                    cl.classId = prog.value("class", "fighter");
                    cl.level   = 1;
                    playerSheet_.classes.clear();
                    playerSheet_.classes.push_back(cl);
                    playerSheet_.experiencePoints = 0;
                    // "abilities": {{"str":14,"dex":10,"con":14,"int":8,"wis":16,"cha":12}} — a
                    // pre-made needs real scores (all-10s made every roll +0, G-30);
                    // "armor_class": 18 — armor is not modelled on the sheet yet, so the
                    // authored AC stands in for chain mail + shield (G-43/G-44).
                    if (prog.contains("abilities") && prog["abilities"].is_object()) {{
                        const auto& ab = prog["abilities"];
                        playerSheet_.attributes.setAll(ab.value("str", 10), ab.value("dex", 10), ab.value("con", 10),
                                                       ab.value("int", 10), ab.value("wis", 10), ab.value("cha", 10));
                    }}
                    playerSheet_.recalculate();
                    if (prog.contains("armor_class") && prog["armor_class"].is_number_integer())
                        playerSheet_.armorClass = prog["armor_class"].get<int>();
                    LOG_INFO("{class_name}", "Player sheet: AC {{}}, STR {{}} DEX {{}} CON {{}} INT {{}} WIS {{}} CHA {{}}",
                             playerSheet_.armorClass,
                             playerSheet_.attributes.get(Phyxel::Core::AbilityType::Strength).total(),
                             playerSheet_.attributes.get(Phyxel::Core::AbilityType::Dexterity).total(),
                             playerSheet_.attributes.get(Phyxel::Core::AbilityType::Constitution).total(),
                             playerSheet_.attributes.get(Phyxel::Core::AbilityType::Intelligence).total(),
                             playerSheet_.attributes.get(Phyxel::Core::AbilityType::Wisdom).total(),
                             playerSheet_.attributes.get(Phyxel::Core::AbilityType::Charisma).total());
                    progressionAutoLevel_ = prog.value("auto_level", true);
                    killXp_      = prog.value("kill_xp", 0);
                    objectiveXp_ = prog.value("objective_xp", 0);
                    // "spells": authored castable list (SpellRegistry ids) — the
                    // combat spellbar builds from this. Unknown ids are dropped
                    // LOUDLY here rather than rendering a dead button. The
                    // registry load is lazy/idempotent and MUST also happen here:
                    // this parse runs before the combat wiring's load, and an
                    // empty registry silently dropped every authored spell once.
                    if (Phyxel::Core::SpellRegistry::instance().count() == 0)
                        Phyxel::Core::SpellRegistry::instance().loadFromDirectory("resources/spells");
                    playerSpells_.clear();
                    if (prog.contains("spells") && prog["spells"].is_array()) {{
                        for (const auto& s : prog["spells"]) {{
                            const std::string id = s.get<std::string>();
                            if (Phyxel::Core::SpellRegistry::instance().getSpell(id))
                                playerSpells_.push_back(id);
                            else
                                LOG_WARN("{class_name}", "progression.spells: unknown spell '{{}}' dropped", id);
                        }}
                    }}
                    // Real spellcasting state: slot table from the class's
                    // casting type + level (PHB tables in SpellSlotTable), save
                    // DC / attack bonus from its casting ability. Authored
                    // spells are LEARNED — cantrips free, leveled ones prepared
                    // — so castSpell can enforce prepared-ness and spend slots.
                    if (!playerSpells_.empty()) {{
                        const auto* cdef = Phyxel::Core::ClassRegistry::instance().getClass(cl.classId);
                        const std::string abilStr = cdef && !cdef->spellcastingAbility.empty()
                                                        ? cdef->spellcastingAbility : "WIS";
                        const std::string castType = cdef && !cdef->spellcastingType.empty()
                                                        ? cdef->spellcastingType : "full";
                        playerCaster_.initialize(cl.classId,
                                                 Phyxel::Core::abilityFromString(abilStr.c_str()),
                                                 cl.level, castType);
                        for (const auto& sid : playerSpells_) {{
                            const auto* sd = Phyxel::Core::SpellRegistry::instance().getSpell(sid);
                            if (!sd) continue;
                            if (sd->isCantrip()) playerCaster_.learnCantrip(sid);
                            else                 playerCaster_.learnSpell(sid, /*prepared=*/true);
                        }}
                        playerTurn_.setSpellcaster(&playerCaster_, &playerSheet_);
                        LOG_INFO("{class_name}", "Spellcaster: {{}} ({{}}, {{}}) DC {{}} atk +{{}}, {{}} slot(s)",
                                 cl.classId, abilStr, castType,
                                 playerTurn_.effectiveSaveDC(), playerTurn_.effectiveSpellAttackBonus(),
                                 playerCaster_.slots().totalRemaining());
                    }}
                    LOG_INFO("{class_name}", "Progression: {{}} {{}} (kill_xp={{}}, objective_xp={{}}, spells={{}})",
                             playerSheet_.raceId, cl.classId, killXp_, objectiveXp_, playerSpells_.size());
                }}

                // "casters": NPC spellcasters (enemies AND companions) the
                // CombatAI casts with —
                //   {{"npc_Rat": {{"class":"wizard","level":1,
                //                 "spells":["fire_bolt","magic_missile"]}}}}
                // Same slot machinery as the player: leveled spells are prepared
                // and really spend slots, cantrips are free.
                if (gameDef.contains("casters") && gameDef["casters"].is_object()) {{
                    if (Phyxel::Core::SpellRegistry::instance().count() == 0)
                        Phyxel::Core::SpellRegistry::instance().loadFromDirectory("resources/spells");
                    for (auto it = gameDef["casters"].begin(); it != gameDef["casters"].end(); ++it) {{
                        const auto& cj = it.value();
                        const std::string classId = cj.value("class", "wizard");
                        const int lvl = std::max(1, cj.value("level", 1));
                        const auto* cdef = Phyxel::Core::ClassRegistry::instance().getClass(classId);
                        const std::string abilStr = cdef && !cdef->spellcastingAbility.empty()
                                                        ? cdef->spellcastingAbility : "INT";
                        const std::string castType = cdef && !cdef->spellcastingType.empty()
                                                        ? cdef->spellcastingType : "full";
                        Phyxel::Core::SpellcasterComponent sc(it.key());
                        sc.initialize(classId, Phyxel::Core::abilityFromString(abilStr.c_str()),
                                      lvl, castType);
                        int learned = 0;
                        if (cj.contains("spells") && cj["spells"].is_array())
                            for (const auto& s : cj["spells"]) {{
                                const std::string sid = s.get<std::string>();
                                const auto* sd = Phyxel::Core::SpellRegistry::instance().getSpell(sid);
                                if (!sd) {{ LOG_WARN("{class_name}", "casters['{{}}']: unknown spell '{{}}' dropped", it.key(), sid); continue; }}
                                if (sd->isCantrip()) sc.learnCantrip(sid);
                                else                 sc.learnSpell(sid, /*prepared=*/true);
                                ++learned;
                            }}
                        LOG_INFO("{class_name}", "NPC caster '{{}}': {{}} {{}} lvl {{}}, {{}} spell(s), {{}} slot(s)",
                                 it.key(), classId, abilStr, lvl, learned, sc.slots().totalRemaining());
                        npcCasters_.emplace(it.key(), std::move(sc));
                    }}
                }}

                // HOSTILES (G-137): who fights the player on sight / when engaged. The
                // authored encounters already say so — every enemy-side participant of a
                // start_combat action, in any scene. (A combat-AI profile is NOT the
                // signal: companions carry one too, and the first build marked Bram,
                // Oswin and Wren hostile.) "hostile": true on an NPC also counts (loader).
                {{
                    auto harvest = [this](const nlohmann::json& triggers) {{
                        if (!triggers.is_array()) return;
                        for (const auto& t : triggers)
                            for (const auto& a : t.value("then", nlohmann::json::array()))
                                if (a.value("type", "") == "start_combat")
                                    for (const auto& pt : a.value("participants", nlohmann::json::array()))
                                        if (!pt.value("player_side", false) && pt.contains("entity_id"))
                                            authoredHostiles_.insert(pt["entity_id"].get<std::string>());
                    }};
                    if (gameDef.contains("triggers")) harvest(gameDef["triggers"]);
                    if (gameDef.contains("scenes") && gameDef["scenes"].is_array())
                        for (const auto& sc : gameDef["scenes"]) {{
                            if (sc.contains("triggers")) harvest(sc["triggers"]);
                            if (sc.contains("definition") && sc["definition"].contains("triggers")) harvest(sc["definition"]["triggers"]);
                        }}
                    LOG_INFO("{class_name}", "authored hostiles: {{}}", authoredHostiles_.size());
                }}

                // "combat_ai": per-NPC tactical profile —
                //   {{"npc_Archer": {{"target":"weakest","preferred_range":25,
                //                    "flee_below_hp":0.3}},
                //    "npc_Acolyte": {{"heal_ally_below":0.6}}}}
                // Absent entities keep the default brute profile (nearest foe,
                // no kiting, fights to the death).
                if (gameDef.contains("combat_ai") && gameDef["combat_ai"].is_object()) {{
                    for (auto it = gameDef["combat_ai"].begin(); it != gameDef["combat_ai"].end(); ++it) {{
                        const auto& tj = it.value();
                        Phyxel::Core::CombatTactics t;
                        const std::string pri = tj.value("target", "nearest");
                        if      (pri == "weakest") t.priority = Phyxel::Core::CombatTactics::Priority::Weakest;
                        else if (pri == "casters") t.priority = Phyxel::Core::CombatTactics::Priority::Casters;
                        else if (pri == "focus")   t.priority = Phyxel::Core::CombatTactics::Priority::Focus;
                        else if (pri != "nearest")
                            LOG_WARN("{class_name}", "combat_ai['{{}}']: unknown target '{{}}' — using nearest", it.key(), pri);
                        t.preferredRangeFeet = tj.value("preferred_range", 0.0f);
                        t.fleeBelowHpFrac    = tj.value("flee_below_hp", 0.0f);
                        t.healAllyBelowFrac  = tj.value("heal_ally_below", 0.0f);
                        // "weapon": an rpg_items id ("mace", "shortsword") -> damage dice from the
                        // item; "attack_bonus": to-hit. Companions fight with real weapons (G-45).
                        t.attackBonus = tj.value("attack_bonus", -1);
                        if (tj.contains("damage_dice") && tj["damage_dice"].is_string())
                            t.damageDice = tj["damage_dice"].get<std::string>();
                        if (tj.contains("weapon") && tj["weapon"].is_string()) {{
                            // A project item with a "weapon" block resolves through WeaponStrike.
                            if (const auto* pi = Phyxel::Core::ItemRegistry::instance().getItem(tj["weapon"].get<std::string>());
                                pi && pi->weapon.is_object())
                                t.weaponItemId = pi->id;
                            auto& items = Phyxel::Core::RpgItemRegistry::instance();
                            if (items.count() == 0) items.loadFromDirectory("resources/rpg_items");
                            const std::string wid = tj["weapon"].get<std::string>();
                            if (const auto* item = items.getItem(wid); item && item->hasWeaponDamage())
                                t.damageDice = item->damageDice.toString();
                            else if (!t.weaponItemId.empty()) {{}}
                            else
                                LOG_WARN("{class_name}", "combat_ai['{{}}']: unknown weapon '{{}}' (resources/rpg_items)", it.key(), wid);
                        }}
                        LOG_INFO("{class_name}", "Tactics '{{}}': target={{}} range={{}}ft flee<{{}} heal<{{}}",
                                 it.key(), pri, t.preferredRangeFeet, t.fleeBelowHpFrac, t.healAllyBelowFrac);
                        npcTactics_[it.key()] = t;
                    }}
                }}

                // PERSISTENT member, not a local: the SceneManager keeps a pointer to
                // this for every later scene transition (menu buttons, triggers).
                auto& subsystems = gameSubsystems_;
                subsystems.chunkManager    = engine.getChunkManager();
                subsystems.npcManager      = npcManager_.get();
                subsystems.entityRegistry  = entityRegistry_.get();
                subsystems.dialogueSystem  = dialogueSystem_.get();
                subsystems.storyEngine     = storyEngine_.get();
                subsystems.camera          = engine.getCamera();
                // G-171: the loader asks the profile's ledger before spawning an authored NPC.
                subsystems.isNpcSlain = [this](const std::string& scene, const std::string& id) {{
                    return playerProfile_.slain.contains(scene, id);
                }};
                subsystems.triggerSystem   = &triggers_;  // game.json "triggers" load here
                subsystems.commandStructure = &command_;  // game.json "squad"/"rank" load here
                subsystems.templateManager = templates_.get();
                subsystems.placedObjectManager = placedObjects_.get();
                subsystems.doorManager = doorManager_.get();
                subsystems.kinematicVoxelManager = kinematicVoxelManager_.get();   // core/Decals.h
                subsystems.itemPropManager = itemProps_.get();   // game.json "pickups"
                // game.json and the packaged structural library are rooted at
                // the executable's working directory. Make this explicit so
                // definition loading never depends on the engine repository CWD.
                subsystems.definitionDirectory = std::filesystem::current_path().string();
                subsystems.grid8TemplateRoot =
                    (std::filesystem::current_path() / "resources" / "templates_g8").string();

                // Wire up entity spawner so the loader can create the player
                subsystems.entitySpawner = [this](const std::string& type,
                        const glm::vec3& pos, const std::string& animFile)
                        -> Phyxel::Scene::Entity* {{
                    auto* entity = spawnEntity(type, pos, animFile);
                    if (entity && type == "animated") {{
                        playerCharacter_ = dynamic_cast<Phyxel::Scene::AnimatedVoxelCharacter*>(entity);
                    }}
                    return entity;
                }};

                // Load HUD panels now that game.json is parsed: a game's own top-level
                // "hud" array overrides the engine default HUD (resources/ui/
                // default_hud.json) — reposition/restyle the health bar, add custom
                // labels, etc. Mirrors the editor's setupGameHud(). Must run BEFORE the
                // multi-scene transition below so the HUD screens already exist when a
                // menu start-scene's loadMenuInto hides them. (game-dev feedback round 5.)
                if (auto* hudUi = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr) {{
                    Phyxel::UI::loadHudInto(*hudUi,
                        gameDef.contains("hud") ? &gameDef["hud"] : nullptr);
                    // A project HUD that draws an equipment screen (visibleWhen equipment.open) makes ToggleCharacter
                    // open it, as the editor does (EndarSpire2 2027-01-01); otherwise C keeps the character sheet.
                    characterKeyOpensEquipment_ = gameDef.contains("hud") &&
                        gameDef["hud"].dump().find("equipment.open") != std::string::npos;
                    // Authored panels (EndarSpire2 2027-01-01): "hudKeys" binds keys to HUD actions; a panel change
                    // updates the cursor and is an event for triggers, as in the editor.
                    {{
                        std::vector<std::pair<int, std::string>> keys;
                        if (gameDef.contains("hudKeys") && gameDef["hudKeys"].is_object())
                            for (const auto& [k, v] : gameDef["hudKeys"].items()) {{
                                const int code = Phyxel::Core::stringToKey(k);
                                if (code == GLFW_KEY_UNKNOWN || !v.is_string()) {{
                                    LOG_WARN("{class_name}", "hudKeys: '{{}}' is not a key name or its action is not a string", k);
                                    continue;
                                }}
                                keys.emplace_back(code, v.get<std::string>());
                            }}
                        auto& hd = renderCoordinator_->hudData();
                        hd.setHudKeys(std::move(keys));
                        hd.onPanelChanged = [this](const std::string& name, bool open) {{
                            panelCursorDirty_ = true;
                            triggers_.onEvent(open ? "hud_panel_opened" : "hud_panel_closed", nlohmann::json{{{{"panel", name}}}});
                        }};
                    }}
                    // Wire the data-driven AI conversation box (hud_ai_dialogue panel):
                    // providers + the text field's submit. Replaces the ImGui dialogue
                    // box for AI conversations. (docs/HudSystem.md §11a.)
                    if (dialogueSystem_)
                        Phyxel::UI::setupAIDialogue(*hudUi, renderCoordinator_->hudData(), dialogueSystem_.get());
                    // The default HUD ships an "End Turn" button (hud_combat_action /
                    // combat_end_turn) that only the EDITOR used to bind — in a shipped
                    // game it rendered and did nothing, so a player who did not want to
                    // attack could never hand the turn over (Ravenmere gap G-02). Mirror
                    // Application::bindCombatHudButtons.
                    for (const auto& [screenName, vis] : hudUi->getScreenList()) {{
                        auto* scr = hudUi->getScreen(screenName);
                        if (!scr) continue;
                        // Attack button: swings at the selected (or hovered) foe; without one it
                        // leaves the hint to explain. Same path a click on the foe takes.
                        if (auto* w = scr->findChild("combat_attack"); w && w->type() == Phyxel::UI::WidgetType::Button) {{
                            static_cast<Phyxel::UI::UIButton*>(w)->onClick = [this] {{
                                if (combatDirector_.mode() == Phyxel::Core::CombatMode::RealTime) {{
                                    std::string target = !hoveredTarget_.empty() ? hoveredTarget_
                                        : realTimePlayerCombat_.selectedTarget();
                                    if (target.empty()) target = realTimePlayerCombat_.nearestEnemy();
                                    const bool ok = partyCommands_.queueSelected(
                                        Phyxel::Core::PartyCommandController::ActionType::Attack,
                                        "", target);
                                    LOG_INFO("{class_name}", "Attack button -> '{{}}' ({{}})",
                                             target,
                                             ok ? "queued" : "refused");
                                    return;
                                }}
                                std::string tgt = playerTurn_.selectedTarget();
                                if (tgt.empty()) tgt = hoveredTarget_;
                                if (tgt.empty()) {{ LOG_INFO("{class_name}", "Attack button: no target selected"); return; }}
                                playerTurn_.setSelectedTarget(tgt);
                                const bool ok = playerTurn_.requestAttack(tgt);
                                LOG_INFO("{class_name}", "Attack button -> '{{}}' ({{}})", tgt, ok ? "ok" : "refused");
                            }};
                        }}
                        if (auto* w = scr->findChild("combat_end_turn"); w && w->type() == Phyxel::UI::WidgetType::Button) {{
                            static_cast<Phyxel::UI::UIButton*>(w)->onClick = [this] {{
                                if (realTimePlayerCombat_.active()) {{
                                    realTimePlayerCombat_.togglePaused();
                                    LOG_INFO("{class_name}", "Tactical pause (button): {{}}",
                                             realTimePlayerCombat_.paused() ? "on" : "off");
                                }} else if (combatDirector_.inCombat() && playerTurn_.isPlayerTurnActive()) {{
                                    LOG_INFO("{class_name}", "End Turn (button)");
                                    playerTurn_.endTurn();
                                }}
                            }};
                        }}
                    }}
                }}

                // G-165: the world-level "dayNight" block. Read from the TOP-LEVEL document, because a
                // multi-scene game never passes it through load() - only each scene does - and the
                // cycle is a property of the world, not of one scene. DayNightCycle is OFF by default
                // and nothing else in a shipped game can turn it on.
                {{
                    Phyxel::Core::DayNightSettings dn;
                    if (Phyxel::Core::GameDefinitionLoader::parseDayNight(gameDef, dn) && renderCoordinator_) {{
                        renderCoordinator_->getDayNightCycle().applySettings(dn);
                        LOG_INFO("{class_name}", "dayNight: {{}}", renderCoordinator_->getDayNightCycle().toJson().dump());
                    }}
                }}
                // The world-level "weather" block (docs/Weather.md), top-level for the same reason.
                {{
                    Phyxel::Core::WeatherSettings wx;
                    if (Phyxel::Core::GameDefinitionLoader::parseWeather(gameDef, wx) && renderCoordinator_) {{
                        renderCoordinator_->getWeather().apply(wx);
                        LOG_INFO("{class_name}", "weather: {{}}", renderCoordinator_->getWeather().toJson().dump());
                    }}
                }}
                // G-164: the world-level "sky" block (celestial bodies: size, brightness, orbit,
                // phase). The editor applied it at four load sites; a shipped game never did, so an
                // authored sky was silently the default one.
                if (gameDef.contains("sky") && gameDef["sky"].is_object() && renderCoordinator_) {{
                    renderCoordinator_->setSkyBodies(Phyxel::Graphics::SkyBodies::fromJson(gameDef["sky"]));
                    LOG_INFO("{class_name}", "sky: {{}} bodies from game.json", renderCoordinator_->getSkyBodies().bodies.size());
                }}
                // game.json "render": character shadow / cull / LOD distances (as the editor).
                if (renderCoordinator_)
                    for (const auto& w : renderCoordinator_->applyRenderSettings(gameDef.value("render", nlohmann::json())))
                        LOG_WARN("{class_name}", "render: {{}}", w);
                // Authored scene lights (game.json "lights"), same helper as the editor.
                if (gameDef.contains("lights") && renderCoordinator_) {{
                    std::string lightError;
                    Phyxel::Graphics::SceneLights::apply(gameDef["lights"], renderCoordinator_->getLightManager(), &lightError);
                    if (!lightError.empty()) LOG_WARN("{class_name}", "game.json lights: {{}}", lightError);
                }}

                // Multi-scene: delegate to SceneManager
                if (Phyxel::Core::GameDefinitionLoader::isMultiScene(gameDef)) {{
                    auto* sm = engine.getSceneManager();
                    if (sm) {{
                        auto manifest = Phyxel::Core::GameDefinitionLoader::parseManifest(gameDef);
                        sm->setSubsystems(&subsystems);

                        // Menu scenes are built on the UISystem (loadMenuInto) and drive the
                        // flow themselves; the built-in shell must not double up. These
                        // callbacks track which kind of scene is active.
                        Phyxel::Core::SceneCallbacks cb = {{}};

                        // Unload cleanup — without these, each scene transition leaks
                        // the previous scene's player/NPCs (stray duplicate characters).
                        cb.clearEntities = [this]() {{
                            if (playerHeldItem_) playerHeldItem_->setCharacter(nullptr);
                            if (entityRegistry_) entityRegistry_->clear();
                            entities_.clear();
                            playerCharacter_ = nullptr;
                            // Turn bodies wrap per-scene characters — clear them with
                            // the entities or the map dangles across transitions; end
                            // any encounter still running against the old scene.
                            if (combatDirector_.inCombat()) combatDirector_.endEncounter();
                            turnBodies_.clear();
                            hoveredTarget_.clear();
                            playerTurn_.setSelectedTarget("");
                            if (interactionManager_) interactionManager_->clearCache();   // G-130
                        }};
                        cb.clearNPCs = [this]() {{
                            if (interactionManager_) interactionManager_->clearCache();   // G-130: the cached NPC dies with the scene
                            if (!npcManager_) return;
                            for (const auto& name : npcManager_->getAllNPCNames())
                                npcManager_->removeNPC(name);
                            npcManager_->clearInactive();
                        }};
                        cb.endDialogue = [this]() {{
                            if (dialogueSystem_ && dialogueSystem_->isActive())
                                dialogueSystem_->endConversation();
                        }};
                        // Loading screen for transitionStyle:"loading_screen" (the
                        // DEFAULT style — without this callback the SceneManager's
                        // setLoadingScreen calls silently no-op and transitions show
                        // a frozen frame; StandaloneParityGaps.md §2). ScreenState::
                        // Loading drives the data-driven "loading:*" overlay in
                        // onRender. onSceneReady (below) or the hide call returns
                        // the shell to Playing, whichever the SceneManager fires.
                        cb.setLoadingScreen = [this](bool show, const std::string& sceneName) {{
                            if (show) {{
                                loadingSceneName_ = sceneName;
                                // G-115: a transition OUT of a menu scene showed nothing - the
                                // menu owned the screen until the world was ready. The menu is
                                // being left: drop it now and put the loading screen up.
                                if (menuSceneActive_) {{
                                    menuSceneActive_ = false;
                                    if (auto* ui = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr)
                                        Phyxel::UI::unloadMenuFrom(*ui);
                                }}
                                if (screen_.getState() != Phyxel::UI::ScreenState::Loading) {{
                                    LOG_INFO("{class_name}", "Loading screen shown (-> '{{}}')", sceneName);
                                    screen_.setState(Phyxel::UI::ScreenState::Loading);
                                }}
                                endSettleHold();   // a hold still in flight ends here - budget back to default (G-181)
                            }} else if (screen_.getState() == Phyxel::UI::ScreenState::Loading && loadingHold_ < 0.0f) {{
                                // Loaded, but the world is still meshing/lighting (the "black
                                // first seconds", G-49): hold the loading screen until the dirty
                                // chunk backlog drains (min 0.5 s, max 4 s), see onUpdate.
                                loadingHold_ = 0.0f;
                            }}
                            if (engine_) updateCursorMode(*engine_);
                        }};
                        cb.onMenuSceneLoaded = [this](const Phyxel::Core::SceneDefinition& scene) {{
                            // Menu scenes render via the UISystem (custom-Vulkan, no ImGui).
                            auto* ui = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr;
                            if (ui && !scene.menuLayout.is_null()) {{
                                Phyxel::UI::MenuActions acts;
                                acts.onHostAction = [this](const nlohmann::json& a) {{ triggers_.executeHostAction(a, "menu"); }};
                                acts.onTransitionScene = [this](const std::string& sceneId) {{
                                    auto* sm = engine_ ? engine_->getSceneManager() : nullptr;
                                    if (!sm || !sm->hasManifest()) return;
                                    // A menu's "New Game" into a WORLD scene starts a run: the intro card
                                    // first (G-116); any other transition goes straight through.
                                    const auto* target = sm->findScene(sceneId);
                                    if (target && target->sceneType != Phyxel::Core::SceneType::Menu) beginRun(sceneId);
                                    else sm->transitionTo(sceneId);
                                }};
                                acts.onQuit = [this]() {{
                                    auto* w = engine_ ? engine_->getWindowManager() : nullptr;
                                    if (w) glfwSetWindowShouldClose(w->getHandle(), GLFW_TRUE);
                                }};
                                // The {{{{token}}}} resolver: without it, menu scenes leave every
                                // {{{{playtime}}}}/{{{{story.<var>}}}} literal on screen.
                                // (game-dev feedback round 5 — UIShowcase.)
                                if (menuTokenResolver_) acts.onResolveVariable = menuTokenResolver_;
                                // Settings widgets in a menu scene (an Options panel): live, saved on every change.
                                fillSettingsActions(acts);
                                {{
                                    auto set = acts.onSetSetting;
                                    acts.onSetSetting = [this, set](const std::string& k, float v) {{
                                        if (set) set(k, v);
                                        settings_.saveToFile("settings.json");
                                    }};
                                    auto setText = acts.onSetSettingText;
                                    acts.onSetSettingText = [this, setText](const std::string& k, const std::string& v) {{
                                        if (setText) setText(k, v);
                                        settings_.saveToFile("settings.json");
                                    }};
                                }}
                                // Save slots: load (another scene changes there first) / delete (the menu is
                                // rebuilt next frame so its {{{{save.*}}}} text follows).
                                auto actsHolder = std::make_shared<Phyxel::UI::MenuActions>();
                                acts.onLoadSlot = [this](const std::string& s) {{
                                    const nlohmann::json r = loadSaveSlot(s);
                                    if (r.contains("error")) triggers_.onEvent("save_load_failed", {{{{"slot", s}}, {{"result", r}}}});
                                }};
                                acts.onDeleteSlot = [this, actsHolder, layout = scene.menuLayout](const std::string& s) {{
                                    const std::string pd = Phyxel::Core::AssetManager::instance().projectDir();
                                    const std::string name = Phyxel::Core::SaveSlots::resolve(pd, s);
                                    const bool ok = Phyxel::Core::SaveSlots::remove(pd, name);
                                    triggers_.onEvent(ok ? "save_slot_deleted" : "save_slot_delete_failed", {{{{"slot", name}}}});
                                    pendingMenuReload_ = [this, actsHolder, layout]() {{
                                        if (auto* u = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr) {{
                                            const auto shown = Phyxel::UI::shownScreensWithPrefix(*u, "menu:");
                                            Phyxel::UI::loadMenuInto(*u, layout, *actsHolder);
                                            Phyxel::UI::restoreShownScreens(*u, "menu:", shown);   // stay on the submenu
                                        }}
                                    }};
                                }};
                                acts.onSelectSlot = [this, actsHolder, layout = scene.menuLayout](int i) {{
                                    Phyxel::Core::SaveSlots::select(i);
                                    const std::string pd = Phyxel::Core::AssetManager::instance().projectDir();
                                    triggers_.onEvent("save_slot_selected", {{{{"index", Phyxel::Core::SaveSlots::selected(pd)}},
                                                                             {{"slot", Phyxel::Core::SaveSlots::resolve(pd, "selected")}}}});
                                    pendingMenuReload_ = [this, actsHolder, layout]() {{
                                        if (auto* u = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr) {{
                                            const auto shown = Phyxel::UI::shownScreensWithPrefix(*u, "menu:");
                                            Phyxel::UI::loadMenuInto(*u, layout, *actsHolder);
                                            Phyxel::UI::restoreShownScreens(*u, "menu:", shown);
                                        }}
                                    }};
                                }};
                                *actsHolder = acts;
                                Phyxel::UI::loadMenuInto(*ui, scene.menuLayout, acts);
                                menuSceneActive_ = true;
                                if (engine_) updateCursorMode(*engine_);
                            }}
                            // menuWorld camera orbit: "cameraPath" in the menu
                            // scene's definition — waypoints [{{position,yaw,
                            // pitch,dwell}}], "loop" (default true). The world
                            // itself was loaded by the SceneManager.
                            menuCamPath_.stop();
                            menuCamPath_.clearWaypoints();
                            const auto& sdef = scene.definition;
                            if (sdef.contains("cameraPath") && sdef["cameraPath"].is_object()) {{
                                const auto& cp = sdef["cameraPath"];
                                if (cp.contains("waypoints") && cp["waypoints"].is_array()) {{
                                    for (const auto& wj : cp["waypoints"]) {{
                                        Phyxel::Graphics::CameraWaypoint wp;
                                        const auto& p = wj.value("position", nlohmann::json::object());
                                        wp.position = {{p.value("x", 0.0f), p.value("y", 0.0f), p.value("z", 0.0f)}};
                                        wp.yaw       = wj.value("yaw", 0.0f);
                                        wp.pitch     = wj.value("pitch", 0.0f);
                                        wp.dwellTime = wj.value("dwell", 0.0f);
                                        menuCamPath_.addWaypoint(wp);
                                    }}
                                }}
                                if (menuCamPath_.waypointCount() >= 2) {{
                                    menuCamPath_.setLooping(cp.value("loop", true));
                                    menuCamPath_.play();
                                    LOG_INFO("{class_name}", "menuWorld camera path playing ({{}} waypoints)",
                                             menuCamPath_.waypointCount());
                                }}
                            }}
                        }};
                        cb.onTransitionFailed = [this](const Phyxel::Core::SceneTransitionResult& r) {{
                            triggers_.onEvent("scene_transition_failed",
                                              {{{{"from", r.fromScene}}, {{"to", r.toScene}}, {{"error", r.error}}}});
                        }};
                        cb.onSceneReady = [this](const std::string& sceneId) {{
                            if (renderCoordinator_) renderCoordinator_->hudData().closeAllPanels();   // panels are per scene
                            auto* smgr = engine_ ? engine_->getSceneManager() : nullptr;
                            const auto* active = smgr ? smgr->getActiveScene() : nullptr;
                            bool isMenu = active && active->sceneType == Phyxel::Core::SceneType::Menu;
                            if (isMenu) return;  // keep the menu visible
                            // Parity with a single-scene game.json (editor: loadWorldCollections): the world
                            // scene's lights, fixtures, ambient emitters / VFX and containers. Before, only the
                            // ROOT definition's were loaded, so a world scene had none (EndarSpire2 2026-12-26).
                            if (active) loadSceneWorldCollections(active->definition);
                            if (active && !pendingSlotLoad_.empty()) {{   // load_slot from another scene
                                const std::string slotName = pendingSlotLoad_;
                                pendingSlotLoad_.clear();
                                const nlohmann::json r = loadSaveSlot(slotName);
                                if (r.contains("error")) triggers_.onEvent("save_load_failed", {{{{"slot", slotName}}, {{"result", r}}}});
                            }}
                            // ...and its own "objectives" (LOTR_FOFTR 2026-12-30). Known ids keep their state.
                            if (active && active->definition.contains("objectives") && active->definition["objectives"].is_array())
                                for (const auto& o : active->definition["objectives"]) {{
                                    if (!o.is_object() || o.value("id", std::string()).empty()) continue;
                                    objectiveTracker_.addObjective(o.value("id", ""), o.value("title", ""),
                                        o.value("description", ""), o.value("category", "main"),
                                        o.value("priority", 0), o.value("hidden", false));
                                }}
                            // The respawn point is this world scene's (player.spawnPoint, else its player start).
                            if (active && smgr->getLastTransitionResult().playerSpawnPointSet)
                                spawnPoint_ = smgr->getLastTransitionResult().playerSpawnPoint;
                            // The NavGrid describes ONE world. It was built once at boot (on the
                            // menu scene's 3x3 title world: 96x96 cells, all walkable) and never
                            // again, so in the town the spawn was "not in grid" and every path
                            // went straight through the buildings — NPCs and the harness walked
                            // into walls (Ravenmere gap G-53). Rebuild it for each world scene
                            // from the chunks this scene actually loaded.
                            if (npcManager_) {{
                                npcManager_->buildNavGrid();
                                LOG_INFO("{class_name}", "navigation: NavGrid rebuilt for scene (pathService={{}})",
                                         npcManager_->getPathService() ? "running" : "NULL");
                                // HOSTILES (G-137): every authored enemy (start_combat participant
                                // on the enemy side, harvested at load) fights the player on sight /
                                // when engaged, not only inside its trigger region. "hostile": true
                                // in the definition also counts (set by the loader).
                                int hostiles = 0;
                                npcManager_->forEachNPC([&](Phyxel::Scene::NPCEntity& n) {{
                                    if (authoredHostiles_.count("npc_" + n.getName()) || authoredHostiles_.count(n.getName()))
                                        n.setHostile(true);
                                    if (n.isHostile()) ++hostiles;
                                }});
                                encounterInitiator_.clearFled();
                                LOG_INFO("{class_name}", "hostiles in scene: {{}}", hostiles);
                            }}
                            // WORLD HEALTH (WalkabilityGateAndPlaytestLoop layer B): from the
                            // spawn, path to every NPC, trigger region and location on the graph
                            // just built, and check there is terrain under the spawn at all. A
                            // failure is a generator defect that escaped the settlement gate -
                            // or an empty world (G-84). Logged here, served as world_health.
                            if (engine_ && playerCharacter_) {{
                                std::vector<Phyxel::Core::WorldHealthAnchor> anchors;
                                if (npcManager_)
                                    npcManager_->forEachNPC([&](Phyxel::Scene::NPCEntity& npc) {{
                                        anchors.push_back({{npc.getName(), "npc", npc.getPosition(), false, 0}});
                                    }});
                                for (const auto& [tid, region] : triggers_.regionTriggers()) {{
                                    const auto& a = region["from"]; const auto& b = region["to"];
                                    glm::vec3 c((a.value("x", 0.0f) + b.value("x", 0.0f)) * 0.5f,
                                                std::min(a.value("y", 0.0f), b.value("y", 0.0f)) + 1.0f,
                                                (a.value("z", 0.0f) + b.value("z", 0.0f)) * 0.5f);
                                    anchors.push_back({{tid, "trigger", c, false, 0}});
                                }}
                                if (auto* locs = engine_->getLocationRegistry())
                                    for (const auto& [lid, loc] : locs->getAllLocations())
                                        anchors.push_back({{lid, "location", loc.position, false, 0}});
                                auto* cm = engine_->getChunkManager();
                                const auto rep = Phyxel::Core::WorldHealth::check(
                                    npcManager_ ? npcManager_->getNavGraph() : nullptr,
                                    [cm](const glm::ivec3& cube) {{ return cm && cm->hasVoxelAt(cube); }},
                                    playerCharacter_->getPosition(), std::move(anchors));
                                lastWorldHealth_ = rep.toJson();
                                if (rep.ok()) LOG_INFO("{class_name}", "{{}}", rep.summary());
                                else          LOG_WARN("{class_name}", "{{}}", rep.summary());
                                // Layer C: every failure is a defect record (playtest/defects.jsonl
                                // next to the executable) - the fix loop's input, one line each.
                                if (!rep.ok()) {{
                                    std::filesystem::create_directories("playtest");
                                    std::ofstream df("playtest/defects.jsonl", std::ios::app);
                                    const std::string when = Phyxel::Core::WorldHealth::timestamp();
                                    auto line = [&](const std::string& invariant, const glm::vec3& pos,
                                                    const std::string& route, const std::string& evidence) {{
                                        nlohmann::json j = {{{{"when", when}}, {{"source", "selfcheck"}}, {{"scene", sceneId}},
                                                            {{"pos", {{pos.x, pos.y, pos.z}}}}, {{"route_label", route}},
                                                            {{"invariant", invariant}}, {{"evidence", evidence}}}};
                                        df << j.dump() << "\\n";
                                    }};
                                    if (!rep.terrainUnderSpawn) line("terrain_under_spawn", rep.spawn, "spawn", "no voxel within 8 cubes below the spawn");
                                    if (!rep.graphAvailable) line("navgraph_available", rep.spawn, "spawn", "no NavGraph at scene ready");
                                    for (const auto& an : rep.anchors)
                                        if (!an.reachable) line("anchor_reachable_from_spawn", an.pos, "spawn -> " + an.kind + " " + an.id, "WorldHealth: no path");
                                }}
                            }}
                            // A world scene is ready: drop any menu and hand control to
                            // gameplay. Setting Playing must NOT depend on a menu having
                            // been shown — a game whose startScene is a world scene
                            // (direct boot) otherwise stays on Intro and gameplay/camera
                            // never initialize (renders garbage).
                            if (menuSceneActive_) {{
                                menuSceneActive_ = false;
                                if (auto* ui = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr)
                                    Phyxel::UI::unloadMenuFrom(*ui);
                            }}
                            if (screen_.getState() == Phyxel::UI::ScreenState::Loading) {{
                                if (loadingHold_ < 0.0f) loadingHold_ = 0.0f;   // settle hold owns the hand-off (G-115)
                            }} else if (!Phyxel::UI::isGameRunning(screen_.getState())) {{
                                screen_.setState(Phyxel::UI::ScreenState::Playing);
                            }}
                            // First WORLD scene of the session: the scene's DB is
                            // now open and the player spawned — restore the saved
                            // profile. ONE attempt per session: re-entering a scene
                            // mid-run must never rewind live progress to an older
                            // save in that scene's DB.
                            if (!profileRestored_) {{
                                profileRestored_ = true;
                                if (loadPlayerProfile())
                                    LOG_INFO("{class_name}", "Restored saved player profile");
                                ensureDefaultActionBar();   // G-150: no-op once arranged
                            }}
                            // Companions travel WITH the player: scene loads clear
                            // all entities, so respawn absent party members near
                            // the player on every world scene, in FOLLOW mode —
                            // they walk with the player in exploration (BG3-style)
                            // and start_combat auto-enlists them on the player's
                            // side when an encounter begins.
                            if (npcManager_ && entityRegistry_ && playerCharacter_) {{
                                for (const auto& m : rpgParty_.getMembers()) {{
                                    if (!m.isAlive || entityRegistry_->getEntity(m.entityId)) continue;
                                    const glm::vec3 at = playerCharacter_->getPosition() + glm::vec3(1.5f, 0.0f, 1.5f);
                                    // Explicit anim file: spawnNPC does NOT default an empty
                                    // path (unlike the game.json loader) — a companion spawned
                                    // with "" has no rig, so the combat TurnActor can never
                                    // bind its body and its turn stalls the whole encounter.
                                    if (npcManager_->spawnNPC(m.name, "resources/animated_characters/humanoid.anim",
                                                              at, Phyxel::Core::NPCBehaviorType::Follow))
                                        LOG_INFO("{class_name}", "Companion '{{}}' rejoined at the player's side", m.name);
                                }}
                            }}
                            if (engine_) updateCursorMode(*engine_);
                        }};
                        voxFoundAttachScenes(cb, engine, renderCoordinator_.get());   // D3-scenes: each scene switched
                        sm->setCallbacks(cb);

                        // The root's "localization" block: a menu scene's "@key" text (EndarSpire2 2026-12-27)
                        for (const auto& w : Phyxel::Core::GameDefinitionLoader::applyLocalization(gameDef))
                            LOG_WARN("{class_name}", "localization: {{}}", w);
                        sm->loadManifest(manifest);
                        // "globalStory": {{"world": {{"variables": {{...}}}}, "arcs": [...]}} — the
                        // manifest parsed this block but NOTHING consumed it, so every
                        // dialogue condition on an authored initial variable failed closed
                        // (Ravenmere gap G-26). Apply the initial variables ONCE here (not
                        // per scene — a scene re-entry must not reset quest progress).
                        if (storyEngine_ && gameDef.contains("globalStory") && gameDef["globalStory"].is_object()) {{
                            const nlohmann::json& gs = gameDef["globalStory"];
                            int applied = 0;
                            if (gs.contains("world") && gs["world"].is_object() &&
                                gs["world"].contains("variables") && gs["world"]["variables"].is_object()) {{
                                const nlohmann::json& vars = gs["world"]["variables"];
                                auto& ws = storyEngine_->getWorldState();
                                for (auto it = vars.begin(); it != vars.end(); ++it) {{
                                    const nlohmann::json& val = it.value();
                                    if      (val.is_boolean())        ws.setVariable(it.key(), val.get<bool>());
                                    else if (val.is_number_integer()) ws.setVariable(it.key(), val.get<int>());
                                    else if (val.is_number_float())   ws.setVariable(it.key(), val.get<float>());
                                    else if (val.is_string())         ws.setVariable(it.key(), val.get<std::string>());
                                    else continue;
                                    ++applied;
                                }}
                            }}
                            LOG_INFO("{class_name}", "globalStory: {{}} initial story variable(s) applied", applied);
                        }}
                        sm->loadStartScene();
                        // Drive the first frame so the scene actually loads
                        sm->update(0.0f);
                        LOG_INFO("{class_name}", "Loaded multi-scene game ({{}} scenes)", manifest.scenes.size());
                    }}
                }} else {{
            // The world section always stays: the switched world boots from it (generator + the DB overlay,
            // or the DB alone) -- the pre-D4 "pre-baked chunks are resident" skip has no Chunk store to test.
                    auto result = Phyxel::Core::GameDefinitionLoader::load(gameDef, subsystems);
                    if (result.playerSpawnPointSet) spawnPoint_ = result.playerSpawnPoint;
                    if (result.success) {{
                        LOG_INFO("{class_name}", "Loaded game: {{}} chunks, {{}} NPCs",
                                 result.chunksGenerated, result.npcsSpawned);
                    }} else {{
                        LOG_ERROR("{class_name}", "Failed to load game: {{}}", result.error);
                        return false;
                    }}
                }}

                // NAVIGATION. buildNavGrid() constructs the NavGraph AND creates
                // and starts the PathService; without it getPathService() returns
                // null and every combat path request is silently skipped. A
                // shipped game never called it — only two debug API endpoints did,
                // lazily — so NPCs in a standalone had no pathfinder at all and
                // walked into walls forever. Measured: two fighters either side of
                // a 3-tall wall with one gap 30u away stood at the wall face for
                // 100 s and never moved a millimetre along it.
                //
                // Must run AFTER the scene loads: it needs loaded chunks to derive
                // its bounds, and warns + returns if the chunk map is empty.
                if (npcManager_) {{
                    npcManager_->buildNavGrid();
                    if (doorManager_) doorManager_->setNavGrid(npcManager_->getNavGrid());
                    LOG_INFO("{class_name}", "navigation: pathService={{}}",
                             npcManager_->getPathService() ? "running" : "NULL");
                }}

                // Held items (weapons, torches) are reconciled every frame by npcHeldItems_,
                // so NPCs spawned by LATER scenes get theirs too (the old load-once
                // equipNpcWeapons never saw them).

                // Restore the saved player profile (camera pose + health + XP/level)
                // from the active scene's world DB, if one was saved by a previous
                // run. Succeeds here only for WORLD-start games (the DB is open);
                // menu-start games restore in onSceneReady at the first world scene.
                if (!profileRestored_ && loadPlayerProfile()) {{
                    profileRestored_ = true;
                    LOG_INFO("{class_name}", "Restored saved player profile");
                }}
                // G-150: lay out the bar for a first run. A no-op once the player has
                // arranged it, so a restored layout is never overwritten.
                ensureDefaultActionBar();

                // Sync input manager with camera after definition load
                auto* input = engine.getInputManager();
                auto* cam = engine.getCamera();
                // No authored camera angle and nothing restored: start the default third-person rig BEHIND the
                // player (the rig's own "behind" yaw), not at the engine's default -135 deg view, which made the
                // first step swing the camera round the player (2026-12-28 launch check).
                // A camera block that names only a player-following mode ({{"mode":"third_person"}}) says nothing
                // about the angle, so it starts behind the player too (2026-12-31 launch check: a mode-only block
                // started at the default -135 deg view and the first step swung the camera round).
                const nlohmann::json camBlock = (gameDef.contains("camera") && gameDef["camera"].is_object())
                    ? gameDef["camera"] : nlohmann::json::object();
                const std::string camMode = camBlock.value("mode", std::string());
                const bool followMode = camMode.empty() || camMode == "third_person" || camMode == "ThirdPerson" ||
                    camMode == "third" || camMode == "chase" || camMode == "Chase" || camMode == "wow" ||
                    camMode == "mmo" || camMode == "first_person" || camMode == "FirstPerson" || camMode == "first";
                if (playerCharacter_ && (!authoredCameraMode_ || followMode) && !profileRestored_ &&
                    !camBlock.contains("yaw") && !camBlock.contains("position"))
                {{
                    cam->setYaw(90.0f - glm::degrees(playerCharacter_->getYaw()));
                    // And sit there: an intro/menu screen draws this pose before the rig first runs.
                    const glm::vec3 track = playerCharacter_->getPosition() + glm::vec3(0.0f, 1.5f, 0.0f);
                    cam->setPosition(track - cam->getFront() * 5.0f);
                }}
                input->setCameraPosition(cam->getPosition());
                input->setYawPitch(cam->getYaw(), cam->getPitch());

                return true;
            }} catch (const std::exception& e) {{
                LOG_ERROR("{class_name}", "Error parsing game.json: {{}}", e.what());
                return false;
            }}
        }}

        // ====================================================================
        // Game Loop
        // ====================================================================

        void {class_name}::onHandleInput(Phyxel::Core::EngineRuntime& engine) {{
            auto* input = engine.getInputManager();
            if (!input) return;

            auto state = screen_.getState();

            // Mouse wheel -> scrollable UI panels (quest logs, lore pages,
            // long lists). Consumed by the topmost scrollable under the
            // cursor; the delta is reset either way so it can't leak into
            // other consumers as a stale value.
            if (auto* wm = engine.getWindowManager()) {{
                const float wheel = wm->getScrollDelta();
                if (wheel != 0.0f) {{
                    bool consumed = false;
                    if (auto* ui = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr) {{
                        double mx = 0.0, my = 0.0;
                        glfwGetCursorPos(wm->getHandle(), &mx, &my);
                        consumed = ui->handleScroll({{static_cast<float>(mx), static_cast<float>(my)}}, wheel);
                    }}
                    // Unconsumed wheel over the battlefield = tactical ZOOM.
                    // (A scrollable panel under the cursor still wins.)
                    // Not gated on inCombat() — same reason as the Q/E/R/F
                    // orbit below: a real-time battle has no encounter, so
                    // gating on one left the sim with no zoom at all.
                    if (!consumed) {{
                        if (auto* rig = gameplayCamera().rig())
                            rig->distance = glm::clamp(rig->distance - wheel * rig->zoomStep,
                                                       rig->distanceMin, rig->distanceMax);
                    }}
                    wm->resetScrollDelta();
                }}
            }}

            // ESC: pause/resume toggle, or close dialogue. EDGE-TRIGGERED — isKeyPressed
            // is held-state, so without this a held ESC would toggle pause every frame.
            const bool escNow = input->isKeyPressed(GLFW_KEY_ESCAPE);
            {{   // G-179: did a key-rebind capture end this frame? (sampled EVERY frame, so a capture
                // completed by an ordinary key does not swallow the next ESC)
                auto* uiCap = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr;
                const uint32_t ends = uiCap ? uiCap->keyCaptureEndCount() : 0u;
                escCaptureEndedThisFrame_ = (ends != escCaptureEndsSeen_);
                escCaptureEndsSeen_ = ends;
            }}
            if (escNow && !escPrev_ && video_.active()) {{
                video_.skip();   // ESC skips a playing video (never pauses over it)
            }} else if (escNow && !escPrev_) {{
                if (dialogueSystem_ && dialogueSystem_->isActive()) {{
                    dialogueSystem_->endConversation();
                    updateCursorMode(engine);
                }} else if (state == Phyxel::UI::ScreenState::Playing) {{
                    screen_.togglePause();
                    updateCursorMode(engine);
                }} else if (state == Phyxel::UI::ScreenState::Paused ||
                           state == Phyxel::UI::ScreenState::Character) {{
                    screen_.resume();
                    updateCursorMode(engine);
                }} else if (state == Phyxel::UI::ScreenState::Settings ||
                           state == Phyxel::UI::ScreenState::Inventory) {{
                    // G-179: ESC is "back one level" in Settings too. The keybindings sub-panel had
                    // no way out (no Back button, and ESC only knew Playing/Paused/Character), so a
                    // player who opened it was stuck. Sub-panel -> the settings main panel; main ->
                    // wherever Settings was opened from. The ESC that CANCELS a key rebind belongs to
                    // the capture (UISystem consumed it): skip when a capture ended this frame.
                    auto* ui = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr;
                    // ...and while a capture is ACTIVE the ESC is the cancel itself: the shell reads the
                    // key before UISystem consumes it in the same frame, so the counter has not moved yet
                    // (first green run: the cancelling ESC also backed out of the panel).
                    if (!escCaptureEndedThisFrame_ && !(ui && ui->isCapturingKey())) {{
                        if (!(ui && Phyxel::UI::backOutOfSubmenu(*ui, "settings"))) {{
                            if (state == Phyxel::UI::ScreenState::Inventory)
                                lootContainers_.closeActive();
                            screen_.goBack();
                            updateCursorMode(engine);
                        }}
                    }}
                }}
            }}
            escPrev_ = escNow;

            // While typing in an AI conversation the player types freely, so the
            // tree-dialogue keybinds below (E / Enter / 1-4) must NOT fire — 'e',
            // Enter, digits are text. AI submit is the UISystem text field; ESC
            // (above) still ends the conversation. (Movement is already suppressed
            // during any dialogue — see onUpdate's !inDialogue gate.)
            const bool aiTyping = dialogueSystem_ && dialogueSystem_->isActive() &&
                                  dialogueSystem_->isAIConversation();

            // Dialogue keys are EDGE-triggered. isKeyPressed() is level-triggered, so a
            // key held across two frames (any 100 ms press at 10-20 FPS, or a normal
            // human press at 60) advanced TWO nodes: Ravenmere's Bram fired his
            // join_party action twice on one Enter, and the same Enter that ended a
            // conversation re-opened it (gap G-29).
            auto dlgEdge = [&](int glfwKey, int slot) {{
                const bool down = input->isKeyPressed(glfwKey);
                const bool edge = down && !dlgKeyDown_[slot];
                dlgKeyDown_[slot] = down;
                return edge;
            }};
            // Interact is an ACTION (E by default; F under the WoW scheme, where E strafes).
            const bool interactDown = input->isActionPressed("Interact");
            const bool eEdge = interactDown && !interactKeyDown_;
            interactKeyDown_ = interactDown;
            // Stable selected-interactable controls. Tab/Shift+Tab explicitly
            // cycles and locks; Backspace returns to automatic scored focus.
            const bool interactionCycleDown = input->isKeyPressed(GLFW_KEY_TAB);
            const bool interactionCycleEdge = interactionCycleDown && !interactionCycleKeyDown_;
            interactionCycleKeyDown_ = interactionCycleDown;
            const bool interactionClearDown = input->isKeyPressed(GLFW_KEY_BACKSPACE);
            const bool interactionClearEdge = interactionClearDown && !interactionClearKeyDown_;
            interactionClearKeyDown_ = interactionClearDown;
            if (state == Phyxel::UI::ScreenState::Playing && interactionManager_ &&
                (!dialogueSystem_ || !dialogueSystem_->isActive())) {{
                if (interactionCycleEdge) {{
                    const bool reverse = input->isKeyPressed(GLFW_KEY_LEFT_SHIFT) ||
                                         input->isKeyPressed(GLFW_KEY_RIGHT_SHIFT);
                    interactionManager_->cycleTarget(reverse ? -1 : 1);
                }}
                if (interactionClearEdge) interactionManager_->clearTargetLock();
            }}
            // Container keyboard path mirrors the visible buttons so packaged
            // automation and keyboard-only players use real input, not API mutation.
            const bool lootTakeAllDown = input->isKeyPressed(GLFW_KEY_SPACE);
            const bool lootTakeAllEdge = lootTakeAllDown && !lootTakeAllKeyDown_;
            lootTakeAllKeyDown_ = lootTakeAllDown;
            const bool lootEquipDown = input->isKeyPressed(GLFW_KEY_R);
            const bool lootEquipEdge = lootEquipDown && !lootEquipKeyDown_;
            lootEquipKeyDown_ = lootEquipDown;
            if (state == Phyxel::UI::ScreenState::Inventory &&
                lootContainers_.activeContainer()) {{
                if (lootTakeAllEdge) {{
                    lootContainers_.transferAllToPlayer(
                        lootContainers_.activeContainerId(), inventory_);
                    savePlayerProfile();
                    if (!lootContainers_.activeContainer() &&
                        screen_.getState() == Phyxel::UI::ScreenState::Inventory) screen_.resume();
                }}
                if (lootEquipEdge) {{
                    for (int i = 0; i < inventory_.size(); ++i) {{
                        const auto stack = inventory_.getSlot(i);
                        if (stack && equipPlayerItem(stack->itemId)) break;
                    }}
                }}
            }}
            // Character sheet (ToggleCharacter, C by default - WoW's character pane;
            // Ravenmere G-133): Playing <-> Character. Not while a conversation owns
            // the keyboard.
            {{
                const bool charDown = input->isActionPressed("ToggleCharacter");
                const bool inDialogue = dialogueSystem_ && dialogueSystem_->isActive();
                if (charDown && !characterKeyDown_ && !inDialogue && characterKeyOpensEquipment_) {{
                    if (equipScreen_.isOpen()) {{
                        if (renderCoordinator_)
                            if (auto h = renderCoordinator_->hudData().resolveAction("equipment.close"))
                                (*h)(Phyxel::UI::HudRecord{{}});
                    }} else if (state == Phyxel::UI::ScreenState::Playing) {{
                        triggers_.executeHostAction(nlohmann::json{{{{"type", "show_equipment"}}, {{"character", "player"}}}}, "input");
                    }}
                    updateCursorMode(engine);
                }} else if (charDown && !characterKeyDown_ && !inDialogue &&
                    (state == Phyxel::UI::ScreenState::Playing || state == Phyxel::UI::ScreenState::Character)) {{
                    screen_.toggleCharacter();
                    updateCursorMode(engine);
                }}
                characterKeyDown_ = charDown;
                // game.json "hudKeys": keys bound to HUD actions (panel.toggle:map ...).
                if (renderCoordinator_)
                    renderCoordinator_->hudData().pollHudKeys([&](int k) {{ return input->isKeyPressed(k); }}, inDialogue);
                if (panelCursorDirty_) {{ panelCursorDirty_ = false; updateCursorMode(engine); }}
                // Player inventory (ToggleInventory, Tab by default): Playing <-> Inventory, the UISystem
                // "hud_inventory" screen. Not while a conversation owns the keyboard or a container is open.
                const bool invDown = input->isActionPressed("ToggleInventory");
                if (invDown && !inventoryKeyDown_ && !inDialogue && !lootContainers_.activeContainer() &&
                    (state == Phyxel::UI::ScreenState::Playing || state == Phyxel::UI::ScreenState::Inventory)) {{
                    screen_.toggleInventory();
                    updateCursorMode(engine);
                }}
                inventoryKeyDown_ = invDown;
            }}
            const bool enterEdge = dlgEdge(GLFW_KEY_ENTER, 1);

            // E key: interact with NPC / advance a TREE dialogue.
            if (!aiTyping && Phyxel::UI::isGameRunning(state) && eEdge) {{
                if (dialogueSystem_ && dialogueSystem_->isActive()) {{
                    dialogueSystem_->advanceDialogue();
                }} else {{
                    // Nothing interactable in range (no prompt showing): the press gathers
                    // settled rubble around the player instead (DebrisInteractionPlan 6b) -
                    // credited by volume, so a shattered cube is still one cube of material.
                    const bool somethingInRange = interactionManager_ && interactionManager_->shouldShowPrompt();
                    if (!somethingInRange && playerCharacter_) {{
                        const auto g = debris().gather(playerCharacter_->getPosition(), 2.5f, 64);
                        for (const auto& [mat, n] : g.items) inventory_.addItem(mat, n);
                        if (g.pieces > 0)
                            LOG_INFO("{class_name}", "Gathered {{}} rubble piece(s)", g.pieces);
                    }}
                    if (interactionManager_) interactionManager_->tryInteract(playerCharacter_);
                    // Interact-gated scene transitions (TransitionMarkers.h): the E press at
                    // a trapdoor/ladder/waystone site fires its trigger.
                    if (playerCharacter_) {{
                        const glm::vec3 pp = playerCharacter_->getPosition();
                        triggers_.onEvent("interact", {{{{"entity", "player"}}, {{"x", pp.x}}, {{"y", pp.y}}, {{"z", pp.z}}}});
                    }}
                }}
            }}

            // Enter key: advance a TREE dialogue (AI submits via the text field).
            if (!aiTyping && dialogueSystem_ && dialogueSystem_->isActive() && enterEdge) {{
                dialogueSystem_->advanceDialogue();
            }}

            // Number keys 1-4: select TREE dialogue choices.
            for (int k = GLFW_KEY_1; k <= GLFW_KEY_4; ++k) {{
                const bool choiceEdge = dlgEdge(k, 2 + (k - GLFW_KEY_1));
                if (!aiTyping && dialogueSystem_ && dialogueSystem_->isActive() && choiceEdge) {{
                    dialogueSystem_->selectChoice(k - GLFW_KEY_1);
                }}
            }}

            // ── ACTION BAR KEYS (G-150) ──────────────────────────────────────────
            // 1-9, 0, -, = fire the bar's twelve slots; P opens the abilities panel
            // you drag from. Gated on dialogue NOT being active because 1-4 are that
            // dialogue's choice keys - otherwise both would answer the same press,
            // and picking dialogue option 2 would also cast whatever is in slot 2.
            {{
                // NAMED ACTIONS, not raw keys: rebindable in Settings -> Keybindings, and a
                // game that wants the number row for something else just moves them.
                const bool talking = dialogueSystem_ && dialogueSystem_->isActive();
                const bool barLive = !aiTyping && !talking && Phyxel::UI::isGameRunning(state);
                for (int i = 0; i < Phyxel::Core::ActionBar::SLOT_COUNT; ++i) {{
                    const bool down = input->isActionPressed("ActionSlot" + std::to_string(i + 1));
                    const bool edge = down && !barKeyDown_[i];
                    barKeyDown_[i] = down;
                    if (edge && barLive) fireActionSlot(i);
                }}
                updateJournalToggle(*input);   // G-168: L opens/closes the journal
                updateUseItem(*input);         // UseItem (U): drink the selected potion (core/ItemUse.h)
                const bool pDown = input->isActionPressed("ToggleAbilities");
                const bool pEdge = pDown && !barKeyDown_[Phyxel::Core::ActionBar::SLOT_COUNT];
                barKeyDown_[Phyxel::Core::ActionBar::SLOT_COUNT] = pDown;
                if (pEdge && barLive) {{
                    spellbookOpen_ = !spellbookOpen_;
                    LOG_INFO("ActionBar", "Abilities panel {{}}", spellbookOpen_ ? "opened" : "closed");
                }}
            }}

            // Character movement + camera are driven by GameShell's
            // updateGameplayCamera() in onUpdate (it samples input through the
            // scene's control scheme, moves the body, frames the camera, and
            // owns mouse capture). Here we only pump InputManager for
            // registered key actions, and only while actually playing.
            bool inDialogue = dialogueSystem_ && dialogueSystem_->isActive();
            if (Phyxel::UI::isGameRunning(screen_.getState()) && !inDialogue && !menuSceneActive_) {{
                input->processInput(engine.getLastDeltaTime());
            }} else {{
                // processInput is the only thing that ages INJECTED keys. When it is
                // gated off (dialogue / pause / menu scene) an injected key never
                // released, so every edge-triggered binding saw it held forever —
                // the harness could not pick a second dialogue choice or close the
                // pause menu (Ravenmere gap G-33). Age the injections regardless.
                input->tickInjection(engine.getLastDeltaTime());
            }}

            // Window resize (G-132): the HUD keeps its logical canvas and is placed into the
            // window - scaled to fit, centred. Input and world labels convert at the UI's edge.
            if (auto* rcUi = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr) {{
                const glm::uvec2 vp = renderCoordinator_->getSwapChainSize();
                if (vp != lastUiWindow_) {{ lastUiWindow_ = vp; rcUi->setWindowSize(vp.x, vp.y); }}
            }}

            // HUD layout LINT (docs/game-production/CombatUiBg3.md increment 2): whenever the set
            // of visible screens changes, measure the layout the way the renderer does and
            // write every cut-off child / overlapping panel pair to playtest/defects.jsonl.
            // A tester should never be the one to notice "the text doesn't fit".
            if (auto* lintUi = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr) {{
                std::string visibleSig;
                for (const auto& n : lintUi->visibleScreenNames()) visibleSig += n + "|";
                // Lint TWO frames after the visible set changes: the render's binding pass
                // (visibleWhen) has then decided which panels really show. Linting on the
                // change frame itself reported a combat banner / compass overlap that never
                // exists (both default visible until bound).
                if (visibleSig != lastLintSignature_) {{ lastLintSignature_ = visibleSig; lintArmFrames_ = 2; }}
                if (lintArmFrames_ > 0 && --lintArmFrames_ == 0) {{
                    const nlohmann::json defects = lintUi->lintLayout();
                    if (defects.is_array() && !defects.empty()) {{
                        std::filesystem::create_directories("playtest");
                        std::ofstream df("playtest/defects.jsonl", std::ios::app);
                        const std::string when = Phyxel::Core::WorldHealth::timestamp();
                        for (const auto& d : defects) {{
                            LOG_WARN("{class_name}", "HUD layout: {{}}", d.value("message", std::string()));
                            nlohmann::json j = {{{{"when", when}}, {{"source", "hud_lint"}}, {{"invariant", "hud_" + d.value("kind", std::string())}},
                                                {{"route_label", d.value("panel", std::string()) + " / " + d.value("other", std::string())}},
                                                {{"evidence", d.value("message", std::string())}}, {{"screens", visibleSig}}}};
                            df << j.dump() << "\\n";
                        }}
                    }}
                }}
            }}

            // BG3 mouse combat: on the player's turn, a left click resolves to
            // attack (enemy under cursor) or move (ground point) through the
            // same PlayerTurnController pick the test API uses. Edge-triggered;
            // cursor is free during combat (updateCursorMode).
            // HOVER TARGETING: resolve whatever the cursor is over each frame
            // so the nameplate under it lights up with its AC / hit chance
            // BEFORE you commit to the click. Uses the same pick the click
            // itself uses, so what you see is what you will hit.
            if (combatDirector_.inCombat() && !inDialogue && renderCoordinator_) {{
                hoveredTarget_.clear();
                if (auto* cam = engine.getCamera()) {{
                    double mx = 0.0, my = 0.0;
                    input->getCurrentMousePosition(mx, my);
                    const glm::uvec2 vp = renderCoordinator_->getSwapChainSize();
                    const float groundY = playerCharacter_ ? playerCharacter_->getPosition().y : 0.0f;
                    auto pick = playerTurn_.resolvePick(
                        *cam, {{static_cast<float>(mx), static_cast<float>(my)}},
                        {{static_cast<float>(vp.x), static_cast<float>(vp.y)}}, groundY);
                    if (pick.kind == Phyxel::Core::PlayerTurnController::PickResult::Kind::Attack)
                        hoveredTarget_ = pick.targetId;
                    // The pointer says what the click will do (BG3): crosshair = attack,
                    // hand = move (your turn), arrow = nothing.
                    if (auto* win = engine.getWindowManager()) {{
                        using CS = Phyxel::UI::WindowManager::CursorShape;
                        win->setCursorShape(!hoveredTarget_.empty() ? CS::Crosshair
                                            : (playerTurn_.isPlayerTurnActive() &&
                                               pick.kind == Phyxel::Core::PlayerTurnController::PickResult::Kind::Move)
                                                ? CS::Hand : CS::Arrow);
                    }}
                }}
            }} else {{
                hoveredTarget_.clear();
                if (auto* win = engine.getWindowManager())
                    win->setCursorShape(Phyxel::UI::WindowManager::CursorShape::Arrow);
            }}

            // Tactical camera control. Mouse-look is deliberately off during
            // combat (it used to leak into pitch and bury the camera under the
            // floor), so the BG3-style view gets its own explicit controls:
            //   Q / E     orbit the battle
            //   R / F     raise / lower the angle, inside the rig's band
            //   wheel     zoom, but only when the UI did not consume it
            //
            // NOT gated on inCombat(). It used to be, which meant a REAL-TIME
            // battle - the mode built to be watched - had no camera controls
            // whatsoever: no turn-based encounter, so this block never ran, and
            // there is no other binding. The player could only trudge around on
            // WASD. Orbiting the view is useful whenever you are not in a
            // dialogue, so that is the only thing it asks now.
            if (!inDialogue && gameplayCamera().rigName() == combatCameraRig_) {{
                auto* look = engine.getInputManager();
                auto* rig  = gameplayCamera().rig();
                const float dt = engine.getLastDeltaTime();
                if (look && rig) {{
                    float yaw = look->getYaw(), pitch = look->getPitch();
                    const float orbitRate = 90.0f;   // deg/sec
                    // ARROW KEYS are the primary controls because they are the
                    // only ones with NO conflict. The original Q/E/R/F set was
                    // half-broken: E is bound to Interact and F to Attack in the
                    // default action map (GameSettings.cpp), so orbiting right
                    // also poked NPCs and "shallower" swung the player's weapon
                    // instead of tilting the camera. Q and R are conflict-free
                    // and stay as aliases; E and F are gone.
                    // Every direction also has a LETTER alias. Not for comfort:
                    // the test API resolves keys by name through stringToKey,
                    // which does not know "LEFT"/"RIGHT"/"UP"/"DOWN", so an
                    // arrows-only scheme is unverifiable by the harness — and an
                    // unverifiable control is one I cannot honestly report as
                    // working. Q/T orbit, R/G pitch; all four are free of the
                    // default action map (unlike E=Interact and F=Attack).
                    const bool left  = input->isKeyPressed(GLFW_KEY_LEFT)  || input->isKeyPressed(GLFW_KEY_Q);
                    const bool right = input->isKeyPressed(GLFW_KEY_RIGHT) || input->isKeyPressed(GLFW_KEY_T);
                    const bool up    = input->isKeyPressed(GLFW_KEY_UP)    || input->isKeyPressed(GLFW_KEY_R);
                    const bool down  = input->isKeyPressed(GLFW_KEY_DOWN)  || input->isKeyPressed(GLFW_KEY_G);
                    if (left)  yaw   -= orbitRate * dt;
                    if (right) yaw   += orbitRate * dt;
                    if (up)    pitch -= 45.0f * dt;   // steeper
                    if (down)  pitch += 45.0f * dt;   // shallower
                    pitch = glm::clamp(pitch, rig->pitchClampMin, rig->pitchClampMax);
                    look->setYawPitch(yaw, pitch);
                }}
            }}

            // SPACE is mode-specific combat time control: End Turn in initiative
            // mode, tactical pause/resume in real-time-with-pause mode.
            {{
                const bool endKey = input->isKeyPressed(GLFW_KEY_SPACE);
                if (endKey && !endTurnKeyDown_ && combatDirector_.inCombat() && !inDialogue) {{
                    if (combatDirector_.mode() == Phyxel::Core::CombatMode::TurnBased &&
                        playerTurn_.isPlayerTurnActive()) {{
                        LOG_INFO("{class_name}", "End Turn (Space)");
                        playerTurn_.endTurn();
                    }} else if (combatDirector_.mode() == Phyxel::Core::CombatMode::RealTime) {{
                        realTimePlayerCombat_.togglePaused();
                        LOG_INFO("{class_name}", "Tactical pause: {{}}",
                                 realTimePlayerCombat_.paused() ? "on" : "off");
                    }}
                }}
                endTurnKeyDown_ = endKey;
            }}

            // KES-F01 party controls. All of these are ordinary player keys and
            // mutate the same typed queues exposed to the HUD/test telemetry:
            // K select, F attack, Z ability, H item, X cancel, V promote,
            // O AI policy. K/O deliberately avoid the default C character-sheet
            // and MMO B inventory bindings.
            {{
                const bool partyInput = Phyxel::UI::isGameRunning(screen_.getState()) &&
                    realTimePlayerCombat_.active() && !inDialogue;
                const bool cycleKey = input->isKeyPressed(GLFW_KEY_K);
                if (cycleKey && !partyCycleKeyDown_ && partyInput)
                    partyCommands_.selectNext();
                partyCycleKeyDown_ = cycleKey;
                std::string target = !hoveredTarget_.empty() ? hoveredTarget_
                    : realTimePlayerCombat_.selectedTarget();
                if (target.empty()) target = realTimePlayerCombat_.nearestEnemy();
                const bool attackKey = input->isActionPressed("Attack");
                if (attackKey && !combatAttackKeyDown_ && partyInput) {{
                    const bool queued = partyCommands_.queueSelected(
                        Phyxel::Core::PartyCommandController::ActionType::Attack, "", target);
                    LOG_INFO("{class_name}", "Party Attack (F): {{}} actor='{{}}' target='{{}}' queue={{}}",
                             queued ? "queued" : "refused",
                             partyCommands_.selectedMember(), target,
                             partyCommands_.totalQueuedCount());
                }}
                combatAttackKeyDown_ = attackKey;
                const bool abilityKey = input->isKeyPressed(GLFW_KEY_Z);
                if (abilityKey && !partyAbilityKeyDown_ && partyInput)
                    partyCommands_.queueSelected(
                        Phyxel::Core::PartyCommandController::ActionType::Ability,
                        "power_attack", target);
                partyAbilityKeyDown_ = abilityKey;
                const bool itemKey = input->isKeyPressed(GLFW_KEY_H);
                if (itemKey && !partyItemKeyDown_ && partyInput)
                    partyCommands_.queueSelected(
                        Phyxel::Core::PartyCommandController::ActionType::Item,
                        "health_potion", partyCommands_.selectedMember());
                partyItemKeyDown_ = itemKey;
                const bool cancelKey = input->isKeyPressed(GLFW_KEY_X);
                if (cancelKey && !partyCancelKeyDown_ && partyInput) {{
                    // Clear the newest WAITING action; with nothing waiting, cancel the running one as before.
                    if (!partyCommands_.cancelNewest(partyCommands_.selectedMember(), "Cancelled by player")) {{
                        const auto& queue = partyCommands_.queue(partyCommands_.selectedMember());
                        if (!queue.empty()) partyCommands_.cancelAction(queue.back().sequence, "Cancelled by player");
                    }}
                }}
                partyCancelKeyDown_ = cancelKey;
                const bool reorderKey = input->isKeyPressed(GLFW_KEY_V);
                if (reorderKey && !partyReorderKeyDown_ && partyInput) {{
                    const auto& queue = partyCommands_.queue(partyCommands_.selectedMember());
                    if (queue.size() > 1) partyCommands_.reorderAction(queue.back().sequence, 0);
                }}
                partyReorderKeyDown_ = reorderKey;
                const bool policyKey = input->isKeyPressed(GLFW_KEY_O);
                if (policyKey && !partyPolicyKeyDown_ && partyInput &&
                    !partyCommands_.selectedMember().empty()) {{
                    using Policy = Phyxel::Core::PartyCommandController::AiPolicy;
                    const Policy current = partyCommands_.aiPolicy(partyCommands_.selectedMember());
                    const Policy next = current == Policy::Manual ? Policy::Assist :
                        current == Policy::Assist ? Policy::Defensive :
                        current == Policy::Defensive ? Policy::Hold : Policy::Manual;
                    partyCommands_.setAiPolicy(partyCommands_.selectedMember(), next);
                }}
                partyPolicyKeyDown_ = policyKey;
            }}

            // CLICK-TO-MOVE / CLICK-TO-INTERACT outside combat (BG3, Ravenmere G-75).
            // Pointer-driven games only: a left click walks the player to the ground
            // point under the cursor along the NPCs' NavGraph, or to an NPC and
            // interacts on arrival (pointerClick below). WASD cancels a walk.
            if (pointerMode_ && !combatDirector_.inCombat() && !inDialogue &&
                renderCoordinator_ && playerCharacter_ &&
                Phyxel::UI::isGameRunning(screen_.getState())) {{
                // WoW mouse: a press-and-release WITHOUT movement is a CLICK (left selects,
                // right interacts / click-to-move when enabled); a press that moves is a
                // DRAG that the camera scheme owns (left orbits, right steers).
                double mx = 0.0, my = 0.0;
                input->getCurrentMousePosition(mx, my);
                const glm::vec2 at{{static_cast<float>(mx), static_cast<float>(my)}};
                const float kClickPx = 5.0f;
                const bool lmb = input->isMouseButtonPressed(GLFW_MOUSE_BUTTON_LEFT);
                const bool rmb = input->isMouseButtonPressed(GLFW_MOUSE_BUTTON_RIGHT);
                if (lmb && !pointerLmbHeld_) pointerLmbPress_ = at;
                if (rmb && !pointerRmbHeld_) pointerRmbPress_ = at;
                const bool lmbMoved = lmb && glm::length(at - pointerLmbPress_) > kClickPx;
                const bool rmbMoved = rmb && glm::length(at - pointerRmbPress_) > kClickPx;
                pointerDragging_ = lmbMoved || rmbMoved;
                if (!lmb && pointerLmbHeld_ && glm::length(at - pointerLmbPress_) <= kClickPx)
                    pointerClick(engine, pointerLmbPress_, /*rightButton=*/false);
                if (!rmb && pointerRmbHeld_ && glm::length(at - pointerRmbPress_) <= kClickPx)
                    pointerClick(engine, pointerRmbPress_, /*rightButton=*/true);
                pointerLmbHeld_ = lmb;
                pointerRmbHeld_ = rmb;
            }} else {{
                pointerLmbHeld_ = pointerRmbHeld_ = false;
                pointerDragging_ = false;
            }}

            if (combatDirector_.inCombat() &&
                (playerTurn_.isPlayerTurnActive() ||
                 combatDirector_.mode() == Phyxel::Core::CombatMode::RealTime) &&
                !inDialogue && renderCoordinator_) {{
                const bool lmb = input->isMouseButtonPressed(GLFW_MOUSE_BUTTON_LEFT);
                if (lmb && !combatLmbHeld_) {{
                    auto* cam = engine.getCamera();
                    if (cam) {{
                        // Cursor position through the InputManager's message-fed
                        // cache, NOT glfwGetCursorPos: GLFW polls the OS cursor
                        // live in normal cursor mode, which diverges from the
                        // event stream the rest of input uses (and from injected
                        // WM_MOUSEMOVE in test harnesses).
                        double mx = 0.0, my = 0.0;
                        input->getCurrentMousePosition(mx, my);
                        const glm::vec2 click{{static_cast<float>(mx), static_cast<float>(my)}};
                        // UI first: HUD widgets (the spellbar) consume the click
                        // before any world pick — no other path routes real
                        // clicks into the UISystem during combat gameplay.
                        bool uiConsumed = false;
                        if (auto* uisys = renderCoordinator_->getUISystem())
                            uiConsumed = uisys->injectClick(click);
                        if (uiConsumed)
                            LOG_INFO("{class_name}", "Combat click ({{}}, {{}}) -> UI",
                                     static_cast<int>(mx), static_cast<int>(my));
                        if (!uiConsumed) {{
                            const glm::uvec2 vp = renderCoordinator_->getSwapChainSize();
                            const glm::vec2 vps{{static_cast<float>(vp.x), static_cast<float>(vp.y)}};
                            const float groundY = playerCharacter_ ? playerCharacter_->getPosition().y : 0.0f;
                            if (combatDirector_.mode() == Phyxel::Core::CombatMode::RealTime) {{
                                const auto pick = playerTurn_.resolvePick(*cam, click, vps, groundY);
                                if (pick.kind == Phyxel::Core::PlayerTurnController::PickResult::Kind::Attack) {{
                                    realTimePlayerCombat_.setSelectedTarget(pick.targetId);
                                    const bool queued = partyCommands_.queueSelected(
                                        Phyxel::Core::PartyCommandController::ActionType::Attack,
                                        "", pick.targetId);
                                    LOG_INFO("{class_name}", "Real-time combat click -> '{{}}' ({{}}; queue={{}})",
                                             pick.targetId, queued ? "queued" : "refused",
                                             partyCommands_.totalQueuedCount());
                                }}
                            }} else if (!armedSpell_.empty()) {{
                                // Armed cast: an enemy under the cursor takes the
                                // spell; anything else cancels the arm (BG3-style).
                                auto pick = playerTurn_.resolvePick(*cam, click, vps, groundY);
                                if (pick.kind == Phyxel::Core::PlayerTurnController::PickResult::Kind::Attack) {{
                                    const bool castOk = playerTurn_.castSpell(armedSpell_, pick.targetId);
                                    LOG_INFO("{class_name}", "Combat click -> cast '{{}}' at '{{}}' ({{}})",
                                             armedSpell_, pick.targetId,
                                             castOk ? "ok" : playerTurn_.castBlockedReason(armedSpell_).c_str());
                                }} else {{
                                    LOG_INFO("{class_name}", "Combat click -> cast '{{}}' cancelled", armedSpell_);
                                }}
                                setArmedSpell("");
                            }} else {{
                                // Clicking a foe SELECTS it — the bracket and
                                // targeting readout persist after the swing —
                                // as well as attacking it.
                                auto pk = playerTurn_.resolvePick(*cam, click, vps, groundY);
                                if (pk.kind == Phyxel::Core::PlayerTurnController::PickResult::Kind::Attack)
                                    playerTurn_.setSelectedTarget(pk.targetId);
                                const char* resolved = playerTurn_.requestPickAt(*cam, click, vps, groundY);
                                LOG_INFO("{class_name}", "Combat click ({{}}, {{}}) -> {{}} (selected '{{}}')",
                                         static_cast<int>(mx), static_cast<int>(my), resolved,
                                         playerTurn_.selectedTarget());
                            }}
                        }}
                    }}
                }}
                combatLmbHeld_ = lmb;
            }} else {{
                combatLmbHeld_ = false;
            }}
        }}

        // One left click at viewport pixels, outside combat: HUD widgets first, then
        // an NPC under the cursor (walk to it, interact on arrival), else the ground
        // under the cursor (walk there). Shared by the real mouse and the test API's
        // pointer_click, so the L4 exercises the shipped path. Returns what happened.
        nlohmann::json {class_name}::pointerClick(Phyxel::Core::EngineRuntime& engine, const glm::vec2& click, bool rightButton) {{
            nlohmann::json out;
            out["x"] = click.x; out["y"] = click.y; out["button"] = rightButton ? "right" : "left";
            auto* cam = engine.getCamera();
            if (!renderCoordinator_ || !playerCharacter_ || !cam) {{ out["result"] = "no_scene"; return out; }}
            if (combatDirector_.inCombat()) {{ out["result"] = "in_combat"; return out; }}
            if (auto* uisys = renderCoordinator_->getUISystem(); uisys && uisys->injectClick(click)) {{
                out["result"] = "ui"; return out;
            }}
            const glm::uvec2 vp = renderCoordinator_->getSwapChainSize();
            const glm::vec2 vps{{static_cast<float>(vp.x), static_cast<float>(vp.y)}};
            if (click.x < 0.0f || click.y < 0.0f || click.x > vps.x || click.y > vps.y) {{
                out["result"] = "off_viewport"; return out;   // only the test API can ask this
            }}
            // 1) an NPC under the cursor (nearest within 32 px of its chest)
            Phyxel::Scene::NPCEntity* hitNpc = nullptr;
            float best = 32.0f;
            if (npcManager_) {{
                npcManager_->forEachNPC([&](Phyxel::Scene::NPCEntity& npc) {{
                    glm::vec2 px;
                    if (!Phyxel::Core::ClickToMove::projectToScreen(
                            *cam, npc.getPosition() + glm::vec3(0.0f, 0.9f, 0.0f), vps, px)) return;
                    if (px.x < 0.0f || px.y < 0.0f || px.x > vps.x || px.y > vps.y) return;   // off-screen
                    const float d = glm::length(px - click);
                    if (d < best) {{ best = d; hitNpc = &npc; }}
                }});
            }}
            if (hitNpc && !rightButton) {{
                // A HOSTILE under the cursor: this is an attack (G-137, "walk up to the
                // alpha wolf but get nothing"). Close enough -> the fight starts now, with
                // an armed spell as the opening action; far -> walk up and start it on
                // arrival. Everyone else: WoW, a left click SELECTS (no walking).
                const auto* hc = hitNpc->getHealthComponent();
                if (hitNpc->isHostile() && (!hc || hc->isAlive())) {{
                    const std::string id = "npc_" + hitNpc->getName();
                    const glm::vec3 npcPos = hitNpc->getPosition();
                    const glm::vec3 me = playerCharacter_->getPosition();
                    const float dist = glm::length(glm::vec2(npcPos.x - me.x, npcPos.z - me.z));
                    if (!armedSpell_.empty()) pendingOpeningCast_ = armedSpell_;
                    if (dist <= Phyxel::Core::EncounterInitiator::kGroupRadius) {{
                        const bool ok = startEncounterAgainst(id, pendingOpeningCast_.empty() ? "attacked by the player"
                                                                                               : "opening spell '" + pendingOpeningCast_ + "'");
                        out["result"] = ok ? "engaged" : "engage_failed"; out["npc"] = hitNpc->getName();
                        return out;
                    }}
                    const bool ok = clickToMove_.requestWalkTo(npcPos, 4.0f, [this, id]() {{
                        startEncounterAgainst(id, "attacked by the player (walked up)");
                    }});
                    LOG_INFO("ClickToMove", "click -> hostile '{{}}' {{}} m away: {{}}", hitNpc->getName(), static_cast<int>(dist),
                             ok ? "walking up to engage" : Phyxel::Core::ClickToMove::resultName(clickToMove_.lastResult()));
                    out["result"] = ok ? "walking_to_engage" : Phyxel::Core::ClickToMove::resultName(clickToMove_.lastResult());
                    out["npc"] = hitNpc->getName();
                    return out;
                }}
                if (!armedSpell_.empty()) setArmedSpell("");   // a spell aimed at a friend: disarm
                LOG_INFO("ClickToMove", "click -> select NPC '{{}}'", hitNpc->getName());
                out["result"] = "selected"; out["npc"] = hitNpc->getName();
                return out;
            }}
            if (hitNpc) {{
                // WoW: a right click on a character INTERACTS (walk into range, then talk).
                const glm::vec3 npcPos = hitNpc->getPosition();
                const float standoff = std::max(0.8f, hitNpc->getInteractionRadius() * 0.8f);
                const bool ok = clickToMove_.requestWalkTo(npcPos, standoff, [this]() {{
                    if (interactionManager_ && playerCharacter_) {{
                        interactionManager_->update(0.0f, playerCharacter_->getPosition(), glm::vec3(0.0f));
                        interactionManager_->tryInteract(playerCharacter_);
                        LOG_INFO("ClickToMove", "arrived at NPC -> interact");
                    }}
                }});
                LOG_INFO("ClickToMove", "click -> NPC '{{}}' at ({{}}, {{}}) standoff {{}}: {{}}",
                         hitNpc->getName(), npcPos.x, npcPos.z, standoff,
                         ok ? "walking" : Phyxel::Core::ClickToMove::resultName(clickToMove_.lastResult()));
                out["result"] = ok ? "walking" : Phyxel::Core::ClickToMove::resultName(clickToMove_.lastResult());
                out["npc"] = hitNpc->getName();
                out["goal"] = {{{{"x", npcPos.x}}, {{"y", npcPos.y}}, {{"z", npcPos.z}}}};
                return out;
            }}
            // 2) the ground: click-to-move only when the game enables it (WoW: off; a
            //    right click on the ground does nothing).
            if (rightButton || !clickToMoveEnabled_) {{ out["result"] = rightButton ? "none" : "click_to_move_off"; return out; }}
            auto* cm = engine.getChunkManager();
            glm::vec3 point;
            const bool hit = cm && Phyxel::Core::ClickToMove::pickGround(
                *cam, click, vps, [cm](const glm::ivec3& c) {{ return cm->hasVoxelAt(c); }}, 200.0f, point);
            if (!hit) {{
                LOG_INFO("ClickToMove", "click ({{}}, {{}}) hit nothing solid", static_cast<int>(click.x), static_cast<int>(click.y));
                out["result"] = "no_hit"; return out;
            }}
            const bool ok = clickToMove_.requestWalkTo(point);
            LOG_INFO("ClickToMove", "click -> ground ({{}}, {{}}, {{}}): {{}} ({{}} waypoints)",
                     point.x, point.y, point.z,
                     ok ? "walking" : Phyxel::Core::ClickToMove::resultName(clickToMove_.lastResult()),
                     clickToMove_.waypoints().size());
            out["result"] = ok ? "walking" : Phyxel::Core::ClickToMove::resultName(clickToMove_.lastResult());
            out["goal"] = {{{{"x", point.x}}, {{"y", point.y}}, {{"z", point.z}}}};
            out["waypoints"] = clickToMove_.waypoints().size();
            return out;
        }}

        // NEW GAME from inside a run (G-129, manual review 2026-09-16: "I died, hit New
        // Game, it did not restart"): before this, start_game only flipped the screen
        // state to Playing - the dead player and the old scene stayed. A fresh run: end
        // the encounter/conversation, drop the run's inventory, coins, quest progress and
        // scene re-entry positions, never resume the old save, and walk the manifest
        // from its start scene again (the player entity is respawned per scene).
        void {class_name}::newGame() {{
            LOG_INFO("{class_name}", "New game: restarting from the start scene");
            introShownThisRun_ = false;   // the next run shows its intro card again (G-116)
            worldOverlaysVisible_ = true; // never carry cinematic suppression into a fresh run
            if (combatDirector_.inCombat()) combatDirector_.endEncounter();
            if (dialogueSystem_ && dialogueSystem_->isActive()) dialogueSystem_->endConversation();
            clickToMove_.cancel();
            inventory_.clear();
            lootContainers_.resetAll();
            for (const auto& member : rpgParty_.getMembers())
                partyCommands_.cancelMember(member.entityId, "New game");
            cinematicTimeline_.clear();
            pathMotion_.clear();
            subtitles_.reset();
            video_.reset();
            semanticPoseHandles_.clear();
            semanticPosePreviousSuspension_.clear();
            partyCombatants_.clear();
            partyDispatched_.clear();
            if (rpgParty_.hasMember("player")) partyCommands_.selectMember("player");
            playerWeaponId_ = initialPlayerWeaponId_;
            wallet_ = Phyxel::Core::Currency{{}};
            objectiveTracker_.clear();
            for (const auto& o : initialObjectives_) {{
                if (!o.is_object()) continue;
                objectiveTracker_.addObjective(o.value("id", ""), o.value("title", ""), o.value("description", ""),
                                               o.value("category", "main"), o.value("priority", 0), o.value("hidden", false));
            }}
            profileRestored_ = true;   // a new run never resumes the previous run's save
            if (auto* sm = engine_ ? engine_->getSceneManager() : nullptr) {{
                sm->clearReentryStates();
                if (sm->hasManifest() && !sm->getManifest().startScene.empty()) {{
                    if (!sm->transitionTo(sm->getManifest().startScene))
                        LOG_WARN("{class_name}", "New game: could not transition to '{{}}'", sm->getManifest().startScene);
                }}
            }}
        }}

        // Character sheet tokens ({{{{sheet.<key>}}}} in resources/ui/character_screen.json;
        // Ravenmere G-133). Resolved when the screen opens, from the live CharacterSheet
        // and the player's HealthComponent, so the sheet shows the CURRENT state.
        std::optional<std::string> {class_name}::characterSheetToken(const std::string& key) const {{
            using AT = Phyxel::Core::AbilityType;
            using Skill = Phyxel::Core::Skill;
            const auto& s = playerSheet_;
            auto signedStr = [](int v) {{ return (v >= 0 ? "+" : "") + std::to_string(v); }};
            auto abilityOf = [](const std::string& k) -> std::optional<AT> {{
                if (k == "str") return AT::Strength;     if (k == "dex") return AT::Dexterity;
                if (k == "con") return AT::Constitution; if (k == "int") return AT::Intelligence;
                if (k == "wis") return AT::Wisdom;       if (k == "cha") return AT::Charisma;
                return std::nullopt;
            }};
            if (key == "name") {{
                // No character creation yet (G-01): the pre-made has no authored name.
                return (s.name.empty() || s.name == "player") ? std::string("Adventurer") : s.name;
            }}
            if (key == "race") {{
                const auto* r = Phyxel::Core::RaceRegistry::instance().getRace(s.raceId);
                return r ? r->name : s.raceId;
            }}
            if (key == "class") {{
                std::string out;
                for (const auto& cl : s.classes) {{
                    const auto* c = Phyxel::Core::ClassRegistry::instance().getClass(cl.classId);
                    if (!out.empty()) out += " / ";
                    out += c ? c->name : cl.classId;
                    if (s.classes.size() > 1) out += " " + std::to_string(cl.level);
                }}
                return out;
            }}
            if (key == "level")       return std::to_string(std::max(1, s.totalLevel()));
            if (key == "xp")          return std::to_string(s.experiencePoints);
            if (key == "xp_next")     return std::to_string(Phyxel::Core::CharacterProgression::xpForLevel(std::min(20, std::max(1, s.totalLevel()) + 1)));
            if (key == "hp" || key == "max_hp") {{
                auto* hc = playerCharacter_ ? playerCharacter_->getHealthComponent() : nullptr;
                const int hp    = hc ? static_cast<int>(std::lround(hc->getHealth()))    : s.currentHP;
                const int maxHp = hc ? static_cast<int>(std::lround(hc->getMaxHealth())) : s.maxHP;
                return std::to_string(key == "hp" ? hp : maxHp);
            }}
            if (key == "ac")          return std::to_string(s.armorClass);
            if (key == "speed")       return std::to_string(s.speed);
            if (key == "initiative")  return signedStr(s.initiative);
            if (key == "proficiency") return signedStr(s.proficiencyBonus());
            if (auto a = abilityOf(key))                       return std::to_string(s.attributes.score(*a));
            if (key.size() > 4 && key.compare(key.size() - 4, 4, "_mod") == 0)
                if (auto a = abilityOf(key.substr(0, key.size() - 4))) return signedStr(s.attributes.modifier(*a));
            if (key.rfind("save_", 0) == 0)
                if (auto a = abilityOf(key.substr(5)))         return signedStr(s.savingThrowBonus(*a));
            if (key.rfind("skill_", 0) == 0) {{
                const std::string want = key.substr(6);
                for (int i = 0; i < static_cast<int>(Skill::COUNT); ++i) {{
                    const auto sk = static_cast<Skill>(i);
                    std::string n = Phyxel::Core::ProficiencySystem::skillName(sk);
                    n.erase(std::remove(n.begin(), n.end(), ' '), n.end());   // "Sleight of Hand" -> SleightofHand
                    if (n.size() != want.size() ||
                        !std::equal(n.begin(), n.end(), want.begin(), [](char a, char b) {{
                            return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }}))
                        continue;
                    return signedStr(s.skillBonus(sk)) + (s.isProficientWith(sk) ? " *" : "");
                }}
            }}
            return std::nullopt;
        }}

        // Start a turn-based encounter (G-137): every trigger, sighting and opening
        // action funnels through here so the enemy side is recorded (escapees are
        // found at the end edge) and the start is logged with its reason.
        void {class_name}::beginEncounterWith(std::vector<Phyxel::Core::CombatDirector::Combatant> combatants,
                                               const std::string& reason,
                                               const std::string& encounterId) {{
            if (combatants.empty()) return;
            clickToMove_.cancel();
            activeEncounterId_ = encounterId;
            encounterHostiles_.clear();
            for (const auto& c : combatants) if (!c.isPlayerSide) encounterHostiles_.push_back(c.entityId);
            Phyxel::Core::DiceSystem dice;
            combatDirector_.beginEncounter(combatants, dice);
            Phyxel::Core::HostActions::assignCombatSides(combatants, entityRegistry_.get());
            faceCombatants();   // square off — everyone faces the enemy
            LOG_INFO("{class_name}", "Combat encounter started: {{}} combatants ({{}})", combatants.size(), reason);
        }}

        // The fight the PLAYER or a SIGHTING starts (G-137): the engaged hostile plus
        // every living hostile within EncounterInitiator::kGroupRadius of it, against the
        // player and the party. The engaged one is the selected target.
        bool {class_name}::startEncounterAgainst(const std::string& npcId, const std::string& reason) {{
            if (combatDirector_.inCombat() || !npcManager_ || !entityRegistry_) return false;
            std::vector<Phyxel::Core::AggroCandidate> cands;
            glm::vec3 anchorPos{{0.0f}}; bool found = false;
            npcManager_->forEachNPC([&](Phyxel::Scene::NPCEntity& n) {{
                Phyxel::Core::AggroCandidate c;
                c.id = "npc_" + n.getName(); c.pos = n.getPosition(); c.hostile = n.isHostile();
                const auto* hc = n.getHealthComponent(); c.alive = !hc || hc->isAlive();
                if (c.id == npcId) {{ anchorPos = c.pos; found = true; }}
                cands.push_back(std::move(c));
            }});
            if (!found) {{ LOG_WARN("{class_name}", "engage '{{}}': no such NPC", npcId); return false; }}
            const auto group = Phyxel::Core::EncounterInitiator::gatherGroup(
                npcId, anchorPos, Phyxel::Core::EncounterInitiator::kGroupRadius, cands);
            if (group.empty()) {{ LOG_INFO("{class_name}", "engage '{{}}': not a living hostile", npcId); return false; }}
            std::vector<Phyxel::Core::CombatDirector::Combatant> combatants;
            {{
                Phyxel::Core::CombatDirector::Combatant c;
                c.entityId = "player"; c.isPlayerSide = true; c.initiativeBonus = 1; c.speed = 30;
                combatants.push_back(c);
            }}
            for (const auto& m : rpgParty_.getMembers()) {{
                if (m.entityId == "player" || !m.isAlive || !entityRegistry_->getEntity(m.entityId)) continue;
                Phyxel::Core::CombatDirector::Combatant c;
                c.entityId = m.entityId; c.isPlayerSide = true; c.initiativeBonus = 1; c.speed = 30;
                combatants.push_back(c);
            }}
            for (const auto& id : group) {{
                Phyxel::Core::CombatDirector::Combatant c;
                c.entityId = id; c.isPlayerSide = false; c.initiativeBonus = 0; c.speed = 30;
                combatants.push_back(c);
            }}
            beginEncounterWith(std::move(combatants), reason, "");
            playerTurn_.setSelectedTarget(npcId);
            return true;
        }}

        void {class_name}::onUpdate(Phyxel::Core::EngineRuntime& engine, float dt) {{
            lastDt_ = dt;  // remembered for menu-scene animations rendered in onRender
            if (pendingMenuReload_) {{ auto f = std::move(pendingMenuReload_); pendingMenuReload_ = nullptr; f(); }}
            if (equipScreen_.isOpen() && screen_.getState() != Phyxel::UI::ScreenState::Inventory) {{
                const nlohmann::json d = {{{{"id", equipScreen_.card().value("id", std::string())}},
                                          {{"character", equipScreen_.target().id}}}};
                equipScreen_.close();
                triggers_.onEvent("equipment_closed", d);
            }}

            // Opt-in standalone test API (dev/test only, `--test`). Start it lazily on
            // the first frame — by now onInitialize has wired every subsystem the API
            // exposes — then drain queued commands each frame (cheap no-op when off).
            if (engine.getConfig().testApiEnabled && !testApiRunning())
                startTestApi(engine, engine.getConfig().apiPort, "{class_name}");
            pumpTestApi();
            voxFoundTick(engine, renderCoordinator_.get(), dt);   // D3-core: the switched world (no-op when opted out)

            // Pump scene transitions every frame, in EVERY screen state — menu-scene
            // buttons and triggers set the transition; this advances it.
            if (auto* sceneMgr = engine.getSceneManager()) {{
                sceneMgr->update(dt);
                // G-115 settle hold: keep the loading screen up after the load until the
                // remesh backlog drains (>= 0.5 s so it never flashes, <= 4 s regardless).
                // G-181: the backlog that matters is the one AROUND THE PLAYER. The streamed
                // surround (G-177) keeps the global queue non-empty for the whole load, so
                // every transition sat at the 4 s cap with 86-173 far chunks queued.
                if (loadingHold_ >= 0.0f) {{
                    loadingHold_ += dt;
                    // G-181: frame the PLAYER while the screen is held. The gameplay update below
                    // returns early unless Playing, so the camera used to sit wherever the previous
                    // scene (or the menu) left it - and the streamer's anchor and the mesh drain's
                    // focus both follow the camera: the hold spent its 4 s meshing the surround
                    // around the OLD place (measured: 56-133 chunks meshed, 24-33 of the 30 region
                    // chunks still dirty at dismissal). Camera only; the body is not driven.
                    if (playerCharacter_ && screen_.getState() == Phyxel::UI::ScreenState::Loading) {{
                        gameplayCamera().setLookSuppressed(true);   // the overlay is up: no mouse orbit behind it
                        updateGameplayCamera(engine, dt, playerCharacter_, /*driveCharacter=*/false);
                    }}
                    // The switched world builds the scene's region during the load itself (no remesh backlog since D4):
                    // hold >= 0.5 s so the screen never flashes.
                    const bool settled = loadingHold_ >= 0.5f;
                    if (settled) {{
                        LOG_INFO("{class_name}", "Loading screen dismissed (settled after {{}} ms)",
                                 static_cast<int>(loadingHold_ * 1000.0f));
                        endSettleHold();
                        if (screen_.getState() == Phyxel::UI::ScreenState::Loading)
                            screen_.setState(menuSceneActive_ ? Phyxel::UI::ScreenState::MainMenu
                                                              : Phyxel::UI::ScreenState::Playing);
                        updateCursorMode(engine);
                    }}
                }}
            }}

            // A menu scene is showing: SceneManager + the menu renderer drive things;
            // skip world/gameplay simulation — but keep the menuWorld camera
            // orbiting (the living title screen).
            // The narrative card continues on Enter / Space as well as its button (G-116).
            // Before the menu-scene return: the card is shown OVER the menu scene.
            if (pendingPartyPick_ != -2) {{
                const int pick = pendingPartyPick_;
                pendingPartyPick_ = -2;
                const nlohmann::json card = partySelect_;
                nlohmann::json data;
                const bool ok = pick >= 0 ? Phyxel::Core::HostActions::partySelectionResult(card, pick, &data)
                                          : card.value("allowCancel", true);
                if (ok && card.is_object() && !card.empty()) {{
                    if (pick < 0) data = {{{{"id", card.value("id", std::string())}}}};
                    data["trigger"] = card.value("trigger", std::string());
                    if (pick >= 0 && card.value("setLeader", false)) {{
                        rpgParty_.setLeader(data["member"].get<std::string>());
                        data["leader"] = true;
                    }}
                    partySelect_ = nlohmann::json();
                    screen_.setState(Phyxel::UI::ScreenState::Playing);
                    if (engine_) updateCursorMode(*engine_);
                    const std::string evt = pick >= 0 ? "party_selection_confirmed" : "party_selection_cancelled";
                    LOG_INFO("{class_name}", "{{}}: {{}}", evt, data.dump());
                    triggers_.onEvent(evt, data);
                }}
            }}
            if (screen_.getState() == Phyxel::UI::ScreenState::Narrative && partySelect_.is_object() && !partySelect_.empty()) {{
                auto* in = engine.getInputManager();
                int key = -1;
                for (int i = 0; in && i < Phyxel::Core::HostActions::kPartySelectionMax; ++i)
                    if (in->isKeyPressed(GLFW_KEY_1 + i)) key = i;
                if (key >= 0 && !partySelectKeyHeld_) pendingPartyPick_ = key;
                partySelectKeyHeld_ = key >= 0;
            }} else if (screen_.getState() == Phyxel::UI::ScreenState::Narrative) {{
                auto* in = engine.getInputManager();
                const bool down = in && (in->isKeyPressed(GLFW_KEY_ENTER) || in->isKeyPressed(GLFW_KEY_KP_ENTER) || in->isKeyPressed(GLFW_KEY_SPACE));
                if (down && !narrativeKeyHeld_) continueNarrative();
                narrativeKeyHeld_ = down;
                // Up/Down scroll a line per frame held, PageUp/PageDown a page per press - through
                // the same handleScroll the wheel uses, at the centre of the card's text box.
                if (in && renderCoordinator_ && screen_.getState() == Phyxel::UI::ScreenState::Narrative)
                    if (auto* ui = renderCoordinator_->getUISystem()) {{
                        const glm::vec2 at{{(140.0f + 500.0f) * ui->width() / 1280.0f, (130.0f + 230.0f) * ui->height() / 720.0f}};
                        float d = 0.0f;
                        if (in->isKeyPressed(GLFW_KEY_UP))   d += 0.25f;
                        if (in->isKeyPressed(GLFW_KEY_DOWN)) d -= 0.25f;
                        const bool pgUp = in->isKeyPressed(GLFW_KEY_PAGE_UP), pgDn = in->isKeyPressed(GLFW_KEY_PAGE_DOWN);
                        if (pgUp && !narrativePageHeld_) d += 4.0f;
                        if (pgDn && !narrativePageHeld_) d -= 4.0f;
                        narrativePageHeld_ = pgUp || pgDn;
                        if (d != 0.0f) ui->handleScroll(at, d);
                    }}
            }}
            if (menuSceneActive_) {{
                if (menuCamPath_.isPlaying()) {{
                    if (auto* cam = engine.getCamera()) menuCamPath_.update(dt, *cam);
                }}
                return;
            }}
            if (menuCamPath_.isPlaying()) menuCamPath_.stop();   // gameplay owns the camera now

            if (!Phyxel::UI::isGameRunning(screen_.getState())) return;

            // Tactical pause is not the menu pause: keep the attached camera,
            // HUD, input, rendering, and test API live while freezing every
            // simulation owner (player animation, NPC AI, projectiles, physics,
            // triggers, story clocks, VFX). Queued actions may still be added
            // from onHandleInput and begin on the first resumed frame.
            if (realTimePlayerCombat_.paused()) {{
                if (playerCharacter_) {{
                    gameplayCamera().setAttackSuppressed(true);
                    gameplayCamera().setLookWhileNotDriving(true);
                    updateGameplayCamera(engine, dt, playerCharacter_,
                                         /*driveCharacter=*/false,
                                         /*advanceCharacter=*/false);
                }}
                if (playerHeldItem_) {{
                    playerHeldItem_->setCharacter(playerCharacter_);
                    playerHeldItem_->setItem(playerWeaponId_);
                    playerHeldItem_->update();
                }}
                return;
            }}

            elapsed_ += dt;

            debris().beginFrame(dt);   // GPU debris CPU-side work (slot tracking, staging)
            auto* physics = engine.getPhysicsWorld();
            if (physics) physics->stepSimulation(dt);

            // GameShell drives the gameplay camera + character control: resolves
            // the rig/scheme from the active scene's camera block (re-resolving
            // after transitions), samples input, moves the body, frames the
            // camera. See docs/CameraControlSystem.md.
            if (playerCharacter_) {{
                // During TURN-BASED combat the TurnActor owns movement: the camera
                // keeps framing the player (tactical rig) but WASD is suppressed.
                // Real-time encounters must retain ordinary locomotion; gating on
                // inCombat() alone made their human player completely immobile.
                // Same during dialogue — the speakers hold their mutual facing
                // (camera-coupled facing would stomp it every frame).
                const bool talking = dialogueSystem_ && dialogueSystem_->isActive();
                if (auto* scheme = gameplayCamera().scheme()) scheme->pointerClicks = pointerMode_;
                // G-123: in combat the body is not driven, but a mouse DRAG still orbits the
                // tactical camera (never during a conversation - the speakers hold their framing).
                const bool turnBasedEncounter =
                    combatDirector_.inCombat() &&
                    combatDirector_.mode() == Phyxel::Core::CombatMode::TurnBased;
                const bool realTimeActionOwned = realTimePlayerCombat_.active() &&
                    (realTimePlayerCombat_.queuedCount() > 0 || realTimePlayerCombat_.paused());
                gameplayCamera().setLookWhileNotDriving(
                    (turnBasedEncounter || realTimeActionOwned) && !talking);
                gameplayCamera().setAttackSuppressed(realTimePlayerCombat_.active());
                // G-150: while the UI is DRAGGING something, the held mouse button belongs
                // to that drag - with the MMO scheme either button held is the look
                // gesture, so dragging a spell icon across the screen also orbited the
                // camera.
                {{
                    auto* dragUi = renderCoordinator_ ? renderCoordinator_->getUISystem() : nullptr;
                    gameplayCamera().setLookSuppressed(dragUi && dragUi->dragActive());
                }}
                // Space is combat time control while a fight runs (End Turn / tactical pause), never also a jump.
                gameplayCamera().setJumpSuppressed(combatDirector_.inCombat());
                // A click-to-move walk owns the body until it ends; WASD cancels it.
                // It still counts as movement for the MMO camera's behind-body
                // follow, even though the controller must not drive the body.
                gameplayCamera().setFollowExternalMotion(clickToMove_.active());
                updateGameplayCamera(engine, dt, playerCharacter_,
                                     /*driveCharacter=*/!turnBasedEncounter && !talking &&
                                                        !clickToMove_.active() &&
                                                        !realTimeActionOwned,
                                     /*advanceCharacter=*/!realTimePlayerCombat_.paused());
                // Persist only a pose owned by the gameplay rig. Detached poses
                // are temporary harness/cinematic views; saving one at victory
                // made the next launch inherit the escape-pod camera pitch.
                if (!cameraDetached()) {{
                    if (auto* cam = engine.getCamera()) {{
                        lastGameplayCameraPosition_ = cam->getPosition();
                        lastGameplayCameraYaw_ = cam->getYaw();
                        lastGameplayCameraPitch_ = cam->getPitch();
                        hasGameplayCameraPose_ = true;
                    }}
                }}

                // Gameplay events -> declarative triggers (win conditions).
                if (playerCharacter_->consumeJustJumped()) triggers_.onEvent("player_jumped");
                if (playerCharacter_->consumeJustLanded()) triggers_.onEvent("player_landed");
            }}

            // Turn-based combat: enemy AI + the player-turn controller tick every
            // frame; both no-op unless an encounter is active. (Mirrors the editor
            // loop — Application.cpp ~3540; the player turn self-binds in tick.)
            // CombatSystem owns post-hit/dodge invulnerability timers for every
            // delivery path. Advance it exactly once on each unpaused gameplay
            // frame; omitting this left the first damaged target invulnerable
            // forever in standalone real-time combat.
            if (combatSystem_) {{
                combatSystem_->update(dt);
                // The equipped weapon's regeneration (docs/WeaponProperties.md W4).
                if (playerCharacter_ && !playerWeaponId_.empty())
                    combatSystem_->tickItemRegeneration(playerCharacter_, playerWeaponId_, dt);
            }}
            combatAI_.tick(dt);
            if (playerCharacter_ && entityRegistry_) {{
                const std::string pid = entityRegistry_->getEntityId(playerCharacter_);
                playerTurn_.setPlayerEntityId(pid);
                realTimePlayerCombat_.setPlayerEntityId(pid);
                combatAI_.setPlayerEntityId(pid);   // companions auto-fight; only the human waits
                Phyxel::Core::HostActions::syncPartySides(rpgParty_, entityRegistry_.get(), pid);
                if (!pid.empty() && !partyPlayerInitialized_) {{
                    if (!rpgParty_.hasMember(pid))
                        rpgParty_.addMember(pid, "Player", std::max(1, playerSheet_.totalLevel()));
                    rpgParty_.setLeader(pid);
                    partyCommands_.setParty(&rpgParty_);
                    partyCommands_.selectMember(pid);
                    partyPlayerInitialized_ = true;
                }}
                partyCommands_.setParty(&rpgParty_);
            }}
            // TACTICAL CAMERA FRAMING: point the combat camera at whoever is
            // ACTING, not permanently at the player. Without this an enemy
            // taking its turn 20 units away happens off-screen and the fight
            // is impossible to follow. The rig anchors between the player and
            // the actor and widens to hold both.
            if (auto* trig = dynamic_cast<Phyxel::Graphics::TacticalRig*>(gameplayCamera().rig())) {{
                bool framed = false;
                if (combatDirector_.inCombat() && entityRegistry_) {{
                    const std::string acting = combatDirector_.currentEntityId();
                    if (!acting.empty()) {{
                        if (auto* e = entityRegistry_->getEntity(acting)) {{
                            // The player's own turn frames the player (weight
                            // 0 keeps the familiar over-the-shoulder framing);
                            // anyone else's turn pulls the camera their way.
                            const bool isPlayer = playerCharacter_ &&
                                                  entityRegistry_->getEntityId(playerCharacter_) == acting;
                            trig->setFocus(e->getPosition(), isPlayer ? 0.0f : 0.5f);
                            framed = true;
                        }}
                    }}
                }}
                if (!framed) trig->clearFocus();
            }}

            // Caster level tracks the live sheet (cantrip dice scale at 5/11/17).
            // Save DC stays the controller default 13 = 8 + prof 2 + mod 3, the
            // standard level-1 full caster (5e PHB math) — deriving it from the
            // sheet's casting ability is a follow-up.
            playerTurn_.setCasterLevel(playerSheet_.totalLevel());
            playerTurn_.tick(dt);
            realTimePlayerCombat_.tick(dt);
            partyCommands_.setCombatActive(realTimePlayerCombat_.active());
            {{   // event auto-pause rules: a new enemy, the abilities panel opening, a new target (same as the editor)
                std::vector<std::string> enemies;
                for (const auto& id : combatDirector_.combatantIds())
                    if (!combatDirector_.isPlayerSide(id)) enemies.push_back(id);
                partyCommands_.notifyEnemies(enemies);
                if (spellbookOpen_ && !autoPauseSpellbookWasOpen_) partyCommands_.notifyAutoPauseEvent("action_menu");
                autoPauseSpellbookWasOpen_ = spellbookOpen_;
                const std::string tgt = realTimePlayerCombat_.selectedTarget();
                if (!tgt.empty() && tgt != autoPauseLastTarget_) partyCommands_.notifyAutoPauseEvent("target_selected", tgt);
                autoPauseLastTarget_ = tgt;
            }}
            {{
                const uint64_t before = partyCommands_.events().empty() ? 0 : partyCommands_.events().back().sequence;
                partyCommands_.tick(dt);
                for (const auto& e : partyCommands_.events())
                    if (e.sequence > before && e.type == "round_started")
                        triggers_.onEvent("combat_round_started", {{{{"round", partyCommands_.round()}}}});
            }}
            {{
                const bool talkingNow = dialogueSystem_ && dialogueSystem_->isActive();
                auto* inp = engine.getInputManager();
                const bool moveKey = inp && (inp->isActionPressed("MoveForward") || inp->isActionPressed("MoveBackward") ||
                                             inp->isActionPressed("MoveLeft") || inp->isActionPressed("MoveRight"));
                if (clickToMove_.active() && (talkingNow || combatDirector_.inCombat() || moveKey)) {{
                    clickToMove_.cancel();   // a conversation, an encounter or the keyboard owns the body
                    LOG_INFO("ClickToMove", "walk cancelled ({{}})", talkingNow ? "dialogue" : combatDirector_.inCombat() ? "combat" : "WASD");
                }}
                clickToMove_.tick(dt);
            }}
            if (clickToMove_.lastResult() != lastWalkResult_) {{
                lastWalkResult_ = clickToMove_.lastResult();
                if (lastWalkResult_ != Phyxel::Core::ClickToMove::Result::Walking && playerCharacter_) {{
                    const glm::vec3 pp = playerCharacter_->getPosition();
                    LOG_INFO("ClickToMove", "walk {{}} at ({{}}, {{}}, {{}}) after {{}} m",
                             Phyxel::Core::ClickToMove::resultName(lastWalkResult_), pp.x, pp.y, pp.z,
                             clickToMove_.walked());
                }}
            }}

            // A combatant killed by ANY path (kill_entity, the health API, a script -- not only CombatSystem
            // damage, which is handled in setOnDamage) leaves the encounter; a side emptying ends it
            // (feedback 2026-12-17: it stayed in_combat and combat_victory never fired). Same sweep as the editor.
            if (combatDirector_.inCombat()) {{
                const auto sweep = combatDirector_.removeFallen([this](const std::string& id) {{
                    auto* e = entityRegistry_ ? entityRegistry_->getEntity(id) : nullptr;
                    if (!e && id == "player") e = playerCharacter_;
                    if (!e) return false;
                    const auto* hc = e->getHealthComponent();
                    return !hc || hc->isAlive();
                }});
                if (sweep.victory && !victoryEmitted_) {{
                    victoryEmitted_ = true;
                    LOG_INFO("{class_name}", "Encounter won — the last enemy is down ('{{}}')", sweep.removed.back());
                    nlohmann::json victory = {{{{"last_kill", sweep.removed.back()}}, {{"reason", "last_enemy_killed"}},
                                               {{"encounter_id", activeEncounterId_}}}};
                    triggers_.onEvent("combat_victory", victory);
                    activeEncounterId_.clear();
                }}
            }}

            // Encounter ownership is mode-specific. Turn-based combat owns NPC
            // bodies and may swap to a tactical camera; real-time combat leaves
            // autonomous behaviors and the attached gameplay camera running.
            const bool inCombatNow = combatDirector_.inCombat();
            if (inCombatNow != wasInCombat_) {{
                // Turn-based combat owns every body on the field: suspend NPC
                // behaviors for the encounter (a live Follow/patrol behavior
                // writes velocity every frame and stalls its TurnActor turn —
                // the L4 probe caught Bram's follow deadzone freezing the
                // whole encounter). Resumed on the exit edge.
                const bool turnBasedCombatNow =
                    inCombatNow && combatDirector_.mode() == Phyxel::Core::CombatMode::TurnBased;
                if (npcManager_)
                    npcManager_->forEachNPC([turnBasedCombatNow](Phyxel::Scene::NPCEntity& n) {{
                        n.setBehaviorSuspended(turnBasedCombatNow);
                    }});
                if (inCombatNow) {{
                    if (turnBasedCombatNow) clickToMove_.cancel(); // TurnActor owns the body
                    if (!combatCameraRig_.empty()) {{
                        preCombatRig_ = gameplayCamera().rigName();
                        if (auto* look = engine.getInputManager())
                            preCombatPitch_ = look->getPitch();
                        if (gameplayCamera().setRigByName(combatCameraRig_))
                            LOG_INFO("{class_name}", "Combat camera: '{{}}'", combatCameraRig_);
                        // Tactical rigs enter at a useful authored angle rather
                        // than inheriting an arbitrary exploration pitch.
                        if (auto* look = engine.getInputManager())
                            look->setYawPitch(look->getYaw(), -52.0f);
                    }}
                    // Spellbar: one button per authored spell (progression.spells).
                    // Click ARMS the spell (ember highlight via the per-element bg
                    // override); the next enemy click casts it. Rebuilt fresh each
                    // encounter, torn down on the exit edge.
                    // The code-built spell bar retired 2026-09-15: spells are rows of the
                    // data-driven action bar (hud_action_bar) now.
                    if (false && !playerSpells_.empty() && renderCoordinator_) {{
                        if (auto* uisys = renderCoordinator_->getUISystem()) {{
                            uisys->removeScreen("hud_spellbar");
                            // The root panel is sized to EXACTLY the bar strip:
                            // a freeLayout UIPanel consumes every click inside
                            // its bounds (modal semantics), so a fullscreen
                            // transparent root would eat all combat clicks —
                            // it ate the cast clicks on the first probe run.
                            // Vertical stack on the right edge, below the
                            // Initiative panel and clear of the action panel +
                            // item hotbar. 220px wide fits the longest SRD-ish
                            // name ("Sacred Flame", 12 chars at 16px/char).
                            const float bw = 220.0f, bh = 34.0f, gap = 8.0f;
                            const float totalH = (bh + gap) * playerSpells_.size() - gap;
                            auto bar = std::make_unique<Phyxel::UI::UIPanel>();
                            bar->id = "hud_spellbar";        // the layout lint names panels by id
                            bar->freeLayout = true;
                            bar->showBackground = false;
                            // Bottom-right, above the action band (health/action bar live in the
                            // bottom 120 px) and clear of the top-right initiative panel.
                            bar->anchor = Phyxel::UI::Anchor::BottomRight;
                            bar->offset = {{-20.0f, -128.0f}};
                            bar->size = {{bw, totalH}};
                            float y = 0.0f;
                            for (const auto& sid : playerSpells_) {{
                                auto btn = std::make_unique<Phyxel::UI::UIButton>();
                                const auto* sdef = Phyxel::Core::SpellRegistry::instance().getSpell(sid);
                                btn->id = "spell_" + sid;
                                btn->text = sdef ? sdef->name : sid;
                                btn->position = {{0.0f, y}};
                                btn->size = {{bw, bh}};
                                btn->onClick = [this, sid] {{ setArmedSpell(armedSpell_ == sid ? "" : sid); }};
                                bar->addChild(std::move(btn));
                                y += bh + gap;
                            }}
                            uisys->addScreen("hud_spellbar", std::move(bar));
                            uisys->showScreen("hud_spellbar");
                            refreshSpellbar();   // slot counts / disabled state from frame one
                        }}
                    }}
                }} else {{
                    const std::string back = preCombatRig_.empty() ? "third_person" : preCombatRig_;
                    // No look snapshot/restore here anymore: the old "pitch
                    // scrambled to +89 during the tactical phase" defect was the
                    // InputManager mouseCaptured leak, fixed at the root in
                    // GameplayCameraController (capture now releases while the
                    // controller isn't driving, so free-cursor click-targeting
                    // never integrates into look). Pinned by
                    // GameplayCameraControllerTest.
                    if (!combatCameraRig_.empty() && gameplayCamera().setRigByName(back))
                        LOG_INFO("{class_name}", "Camera restored: '{{}}' (combat over)", back);
                    // Entering tactical view deliberately forces a steep pitch.
                    // Restore the exploration pitch with the rig; otherwise a
                    // third-person game returns from every encounter looking
                    // almost straight down at the floor/ceiling (G-185).
                    if (!combatCameraRig_.empty())
                        if (auto* look = engine.getInputManager())
                            look->setYawPitch(look->getYaw(), preCombatPitch_);
                    if (renderCoordinator_)
                        if (auto* uisys = renderCoordinator_->getUISystem())
                            uisys->removeScreen("hud_spellbar");
                    armedSpell_.clear();
                    // The encounter can also end WITHOUT a last kill: the last hostile
                    // ESCAPED (morale flee, CombatAISystem G-31). Quest triggers gate
                    // on combat_victory, so emit it here too — once per encounter, and
                    // only if the player side is still standing.
                    auto* playerHc = playerCharacter_ ? playerCharacter_->getHealthComponent() : nullptr;
                    if (!victoryEmitted_ && !combatDirector_.playerSideWiped() &&
                        (!playerHc || playerHc->isAlive())) {{
                        victoryEmitted_ = true;
                        LOG_INFO("{class_name}", "Encounter over — the last hostile escaped");
                        nlohmann::json victory = {{{{"last_kill", ""}}, {{"reason", "enemies_escaped"}},
                                                   {{"encounter_id", activeEncounterId_}}}};
                        triggers_.onEvent("combat_victory", victory);
                        activeEncounterId_.clear();
                    }}
                }}
                if (inCombatNow) victoryEmitted_ = false;   // enter edge: arm for this encounter
                if (!inCombatNow) {{
                    // Whoever on the enemy side is still alive ESCAPED (G-31): beaten, not
                    // brave — it keeps its distance for kFledCooldownSec, then may re-engage
                    // on sight; a click on it is always a fight (G-137).
                    const double now = glfwGetTime();
                    for (const auto& id : encounterHostiles_) {{
                        auto* e = entityRegistry_ ? entityRegistry_->getEntity(id) : nullptr;
                        const auto* hc = e ? e->getHealthComponent() : nullptr;
                        if (e && (!hc || hc->isAlive())) {{
                            encounterInitiator_.noteFled(id, now);
                            LOG_INFO("{class_name}", "'{{}}' escaped the encounter: no re-engagement on sight for {{}} s", id,
                                     static_cast<int>(Phyxel::Core::EncounterInitiator::kFledCooldownSec));
                        }}
                    }}
                    encounterHostiles_.clear();
                    pendingOpeningCast_.clear();
                }}
                wasInCombat_ = inCombatNow;
                if (engine_) updateCursorMode(*engine_);
            }}

            // Advance trigger timers/regions and run fired actions (gameplay only —
            // timers do not tick while paused or in menus).
            if (respawnIn_ >= 0.0f) {{   // player.deathPolicy "respawn"
                respawnIn_ -= dt;
                if (respawnIn_ < 0.0f)
                    triggers_.executeHostAction(nlohmann::json{{{{"type", "respawn_player"}}}}, "death");
            }}
            triggers_.update(dt, [this](const std::string& id, glm::vec3& out) -> bool {{
                if (id == "player" && playerCharacter_) {{
                    out = playerCharacter_->getPosition();
                    return true;
                }}
                return false;
            }});

            if (npcManager_) npcManager_->update(dt);
            cinematicTimeline_.tick(dt);
            pathMotion_.tick(dt);
            npcMoves_.tick(dt, npcManager_.get());
            subtitles_.tick(dt);
            {{
                Phyxel::Core::PlayerFeedback::Events evs;
                playerFeedback_.tick(dt, [this](const std::string& id, glm::vec3& out) {{ return resolveActorPosition_(id, out); }},
                                     renderCoordinator_ ? renderCoordinator_->getVfxSystem() : nullptr, &evs);
                for (auto& [n, d] : evs) triggers_.onEvent(n, d);
                if (auto* cam = engine_ ? engine_->getCamera() : nullptr) {{
                    glm::vec3 sp; float sy, spt;
                    playerFeedback_.shake(&sp, &sy, &spt);
                    cam->setShake(sp, sy, spt);
                }}
            }}
            video_.tick(dt);   // decodes to its own clock; ends -> video_finished + on_complete

            // SIGHTINGS (G-137): out of combat, a hostile that sees the player (within
            // EncounterInitiator::kSightRange, eye line clear through the voxels) starts
            // the fight itself; an escapee waits out its cooldown first. Scanned 4x/s.
            aggroClock_ += dt;
            if (!combatDirector_.inCombat() && npcManager_ && playerCharacter_ && aggroClock_ >= 0.25f &&
                Phyxel::UI::isGameRunning(screen_.getState()) && !(dialogueSystem_ && dialogueSystem_->isActive())) {{
                aggroClock_ = 0.0f;
                auto* cm = engine.getChunkManager();
                const glm::vec3 me = playerCharacter_->getPosition();
                const double now = glfwGetTime();
                auto blocked = [cm](const glm::vec3& a, const glm::vec3& b) -> bool {{
                    if (!cm) return false;
                    const glm::vec3 d = b - a; const float len = glm::length(d);
                    if (len < 1e-3f) return false;
                    return Phyxel::Utils::marchVoxels(a, d / len, len, [cm](const glm::ivec3& c) {{ return cm->hasVoxelAt(c); }}).hit;
                }};
                std::string spotter;
                npcManager_->forEachNPC([&](Phyxel::Scene::NPCEntity& n) {{
                    if (!spotter.empty() || !n.isHostile()) return;
                    const auto* hc = n.getHealthComponent();
                    if (hc && !hc->isAlive()) return;
                    const std::string id = "npc_" + n.getName();
                    if (!encounterInitiator_.mayEngage(id, now)) return;
                    if (Phyxel::Core::EncounterInitiator::notices(n.getPosition(), me, Phyxel::Core::EncounterInitiator::kSightRange, blocked))
                        spotter = id;
                }});
                if (!spotter.empty()) startEncounterAgainst(spotter, spotter + " spotted the player");
            }}
            // OPENING CAST (G-137): a spell armed out of combat is the first action of the
            // fight it started, released as soon as the player's turn binds.
            if (!pendingOpeningCast_.empty() && combatDirector_.inCombat() &&
                playerTurn_.isPlayerTurnActive() && !playerTurn_.isBusy()) {{
                const std::string spell = pendingOpeningCast_, tgt = playerTurn_.selectedTarget();
                pendingOpeningCast_.clear();
                const bool ok = !tgt.empty() && playerTurn_.castSpell(spell, tgt);
                LOG_INFO("{class_name}", "Opening cast '{{}}' at '{{}}': {{}}", spell, tgt,
                         ok ? "ok" : playerTurn_.castBlockedReason(spell).c_str());
                setArmedSpell("");
            }}
            updateCommand(dt);   // officers re-evaluate on their own cadence
            // Held items ride the grip bone and their effects (a torch's flame + light) follow.
            if (npcHeldItems_ && npcManager_) npcHeldItems_->update(*npcManager_);
            if (playerHeldItem_) {{
                playerHeldItem_->setCharacter(playerCharacter_);
                playerHeldItem_->setItem(playerWeaponId_);
                playerHeldItem_->update();
            }}
            if (rangedWeapons_) rangedWeapons_->update(dt);
            if (itemEffects_) itemEffects_->update(dt);
            if (storyEngine_) storyEngine_->update(dt);
            if (speechBubbleManager_) speechBubbleManager_->update(dt);

            // AI decision log clock (separate from the engine log — it records
            // WHY each combatant chose what it chose; see combat_log.jsonl and
            // POST /api/rpg/combat/log).
            Phyxel::Core::CombatLog::instance().tick(dt);

            // VFX: the director drains queued casts into the particle system
            // and integrates it. WITHOUT this the standalone spawns spell
            // effects that never tick and never draw — the VfxDirector logged
            // "Cast 'guiding_bolt' ... (1 emissions)" while the screen showed
            // nothing at all. (Editor parity: Application.cpp ~3436.)
            if (renderCoordinator_) renderCoordinator_->updateVfx(dt);

            // KES-F15: one camera-relative selection model owns both the prompt
            // and the action. Passing zero here made raw handler priority choose
            // nearby NPCs regardless of the visible target (Trask stole the
            // Endar Spire door). The scored selector keeps a broad proximity
            // fallback while preferring what the camera actually faces.
            if (interactionManager_ && playerCharacter_) {{
                const glm::vec3 interactionFront = engine_ && engine_->getCamera()
                    ? engine_->getCamera()->getFront() : glm::vec3(0.0f);
                interactionManager_->update(dt, playerCharacter_->getPosition(), interactionFront);
            }}

            if (dialogueSystem_) dialogueSystem_->update(dt);

            // Doors own kinematic voxel transforms; update them before their
            // collider boxes are fed into the CPU/GPU physics worlds below.
            if (doorManager_) doorManager_->update(dt);

            // GPU debris movers (DebrisInteractionPlan Phase 3 via DebrisRuntime): every
            // animated character, doors/held weapons, and CPU bodies push debris. Fed after
            // every owner updated this frame; the CPU step already ran above, so bodies are at
            // their post-step pose (their obstacles reach the CPU world on the next step).
            {{
                const glm::vec3 eye = engine.getCamera() ? engine.getCamera()->getPosition() : glm::vec3(0.0f);
                std::vector<Phyxel::Scene::AnimatedVoxelCharacter*> chars;
                chars.push_back(playerCharacter_);
                for (auto& e : entities_) chars.push_back(dynamic_cast<Phyxel::Scene::AnimatedVoxelCharacter*>(e.get()));
                if (npcManager_)
                    npcManager_->forEachNPC([&](Phyxel::Scene::NPCEntity& n) {{ chars.push_back(n.getAnimatedCharacter()); }});
                debris().feedCharacters(chars, eye);
                debris().feedKinematicObjects(kinematicVoxelManager_.get(), dt, eye);
                debris().feedRigidBodies(eye);
            }}
        }}

        void {class_name}::onRender(Phyxel::Core::EngineRuntime& engine) {{
            auto* window = engine.getWindowManager();
            if (window && window->isMinimized()) return;

            auto* imgui = engine.getImGuiRenderer();
            if (imgui) {{
                imgui->newFrame();

                auto state = screen_.getState();

                // Data-driven screen overlays (pause / intro / victory / credits)
                // replace the old ImGui ScreenState screens (docs/HudSystem.md §11a).
                // Map the state to a "<name>:*" UISystem overlay, (un)load it on change,
                // and drive its clicks. They render with the rest of the UISystem in
                // renderCoordinator_->render() below (pause = a scrim over the frozen
                // world; intro/victory/credits = full-screen). A sceneType:"menu" scene
                // owns the screen itself, so no ScreenState overlay while one is active.
                if (renderCoordinator_) {{
                    if (auto* ui = renderCoordinator_->getUISystem()) {{
                        std::string want;
                        if (state == Phyxel::UI::ScreenState::Narrative)   // over a menu scene too (G-116)
                            want = (partySelect_.is_object() && !partySelect_.empty()) ? "party_select" : "narrative";
                        else if (!menuSceneActive_) {{
                            switch (state) {{
                                case Phyxel::UI::ScreenState::MainMenu: want = "mainmenu"; break;
                                case Phyxel::UI::ScreenState::Paused:   want = "pause";    break;
                                case Phyxel::UI::ScreenState::Intro:    want = "intro";    break;
                                case Phyxel::UI::ScreenState::Victory:  want = "victory";  break;
                                case Phyxel::UI::ScreenState::Credits:  want = "credits";  break;
                                case Phyxel::UI::ScreenState::GameOver: want = "game_over"; break;
                                case Phyxel::UI::ScreenState::Settings: want = "settings"; break;
                                case Phyxel::UI::ScreenState::Loading:  want = "loading";  break;
                                case Phyxel::UI::ScreenState::Character: want = "character"; break;
                                default: break;
                            }}
                        }}
                        if (want != activeDataScreen_) {{
                            if (activeDataScreen_ == "pause") Phyxel::UI::unloadPauseMenuFrom(*ui);
                            else if (!activeDataScreen_.empty()) Phyxel::UI::unloadGameScreenFrom(*ui, activeDataScreen_);
                            if (!want.empty()) {{
                                Phyxel::UI::MenuActions a;
                                a.onResolveVariable = [this](const std::string& t) -> std::optional<std::string> {{
                                    if (t == "title")   return std::string("{class_name}");
                                    if (t == "tagline") return std::string("{game_tagline}");
                                    if (t == "loading_target") return loadingSceneName_;
                                    if (auto v = Phyxel::Core::HostActions::partySelectionToken(partySelect_, t)) return v;
                                    if (t.rfind("narrative.", 0) == 0) {{   // the card being shown (G-116)
                                        const std::string k = t.substr(10);
                                        if (k == "title")  return narrative_.value("title", std::string("{class_name}"));
                                        if (k == "button") return narrative_.value("button", std::string("Continue"));
                                        if (k == "text") {{
                                            std::string body;
                                            const auto& tx = narrative_.contains("text") ? narrative_["text"] : nlohmann::json();
                                            if (tx.is_array()) {{
                                                for (const auto& p : tx) if (p.is_string()) body += (body.empty() ? "" : "\\n\\n") + p.get<std::string>();
                                            }} else if (tx.is_string()) body = tx.get<std::string>();
                                            return body;
                                        }}
                                        return std::nullopt;
                                    }}
                                    if (t.rfind("sheet.", 0) == 0) return characterSheetToken(t.substr(6));
                                    // {{keybind.<Action>}} -> current key for the keybindings sub-panel rows.
                                    if (t.rfind("keybind.", 0) == 0) {{
                                        const auto* b = settings_.findBinding(t.substr(8));
                                        if (!b) {{
                                            // Not in settings.json (an older file) - the live input map still has the default.
                                            auto* im = engine_ ? engine_->getInputManager() : nullptr;
                                            const int k = im ? im->getActionKey(t.substr(8)) : 0;
                                            return k > 0 ? Phyxel::Core::keyToString(k) : std::string("(unbound)");
                                        }}
                                        std::string s = Phyxel::Core::keyToString(b->key);
                                        if (b->modifiers) s = Phyxel::Core::modifiersToString(b->modifiers) + "+" + s;
                                        return s;
                                    }}
                                    return std::nullopt;
                                }};
                                a.onResume      = [this]() {{ screen_.resume();           if (engine_) updateCursorMode(*engine_); }};
                                a.onContinue    = [this]() {{ continueNarrative(); }};
                                a.onStartGame   = [this]() {{
                                    // New Game while a WORLD scene is active (after Game Over -> Main Menu,
                                    // or from the pause menu) restarts the run; at boot it just starts.
                                    auto* sm = engine_ ? engine_->getSceneManager() : nullptr;
                                    const auto* active = sm ? sm->getActiveScene() : nullptr;
                                    if (active && active->sceneType != Phyxel::Core::SceneType::Menu) newGame();
                                    else beginRun("");   // "" = no scene to load: the card, then startGame()
                                    if (engine_) updateCursorMode(*engine_);
                                }};
                                a.onSettings    = [this]() {{ screen_.toggleSettings();   if (engine_) updateCursorMode(*engine_); }};
                                a.onMainMenu    = [this]() {{ screen_.returnToMainMenu(); if (engine_) updateCursorMode(*engine_); }};
                                a.onShowCredits = [this]() {{ screen_.showCredits(); }};
                                a.onQuit        = [this]() {{ auto* w = engine_ ? engine_->getWindowManager() : nullptr; if (w) glfwSetWindowShouldClose(w->getHandle(), GLFW_TRUE); }};
                                // Settings "Back": persist + return to the previous screen.
                                a.onBack = [this]() {{
                                    settings_.saveToFile("settings.json");
                                    screen_.goBack();
                                    if (engine_) updateCursorMode(*engine_);
                                }};
                                fillSettingsActions(a);   // the settings widgets (shared with menu scenes)
                                // A project's own end-screen buttons (EndarSpire2 2027-01-02): scene changes and
                                // host actions, as menu scenes run them. Into a world scene it starts a run.
                                a.onTransitionScene = [this](const std::string& sceneId) {{
                                    auto* sm = engine_ ? engine_->getSceneManager() : nullptr;
                                    if (!sm || !sm->hasManifest()) return;
                                    const auto* target = sm->findScene(sceneId);
                                    if (target && target->sceneType != Phyxel::Core::SceneType::Menu) {{ beginRun(sceneId); return; }}
                                    screen_.setState(Phyxel::UI::ScreenState::Loading);
                                    sm->transitionTo(sceneId);
                                }};
                                a.onHostAction = [this](const nlohmann::json& act) {{ triggers_.executeHostAction(act, "menu"); }};
                                if (want == "party_select") {{
                                    a.onSelectOption = [this](int i) {{ pendingPartyPick_ = i; }};
                                    a.onBack = partySelect_.value("allowCancel", true)
                                        ? std::function<void()>([this]() {{ pendingPartyPick_ = -1; }}) : std::function<void()>();
                                }}
                                if (want == "pause") Phyxel::UI::loadPauseMenuInto(*ui, a);
                                else                 Phyxel::UI::loadGameScreenInto(*ui, want, a,
                                    want == "party_select" ? partySelect_.value("screen", std::string()) : std::string());
                            }}
                            activeDataScreen_ = want;
                        }}
                        if (!want.empty()) ui->handleInput(engine.getInputManager());
                    }}
                }}

                // A sceneType:"menu" scene owns the screen. It renders via the UISystem
                // (custom-Vulkan, inside renderCoordinator_->render()) — no ImGui menu.
                // Drive UISystem input so menu buttons are clickable.
                if (menuSceneActive_) {{
                    if (renderCoordinator_) {{
                        if (auto* ui = renderCoordinator_->getUISystem())
                            ui->handleInput(engine.getInputManager());
                    }}
                    imgui->endFrame();
                    if (renderCoordinator_) renderCoordinator_->render();
                    return;
                }}

                switch (state) {{
                case Phyxel::UI::ScreenState::Intro:
                case Phyxel::UI::ScreenState::Victory:
                case Phyxel::UI::ScreenState::Credits:
                case Phyxel::UI::ScreenState::GameOver:
                    // Intro / Victory / Credits are now data-driven "intro:*" /
                    // "victory:*" / "credits:*" UISystem overlays loaded + driven by the
                    // reconcile above (no ImGui). Enter Victory from gameplay with
                    // screen_.showVictory() when your win condition is met. Nothing to
                    // draw here. (docs/HudSystem.md §11a.)
                    break;

                case Phyxel::UI::ScreenState::MainMenu:
                    // Fallback title screen is now the data-driven "mainmenu:*" UISystem
                    // overlay loaded + driven by the reconcile above (no ImGui). Games
                    // with a sceneType:"menu" start scene render that menu scene instead.
                    // (docs/HudSystem.md §11a.)
                    break;

                case Phyxel::UI::ScreenState::Playing:
                    // Gameplay: the data-driven HUD (health/hotbar/objectives/combat/
                    // countdown) renders via the UISystem in renderCoordinator_->render().
                    // Timer-trigger countdowns now bind to the hud_countdown panel
                    // (countdown.active/countdown.text providers) — no ImGui. (§11a.)
                    break;

                case Phyxel::UI::ScreenState::Paused:
                    // Pause menu is now the data-driven "pause:*" UISystem overlay
                    // loaded/driven above (no ImGui) — nothing to draw here.
                    break;

                case Phyxel::UI::ScreenState::Inventory:
                    // Both screens are UISystem modules drawn by renderCoordinator_->render() (no ImGui):
                    // "hud_loot_container" while a container is open, else "hud_inventory". They take
                    // the mouse while up, so drive the UISystem's full input pass.
                    if (renderCoordinator_) {{
                        if (auto* ui = renderCoordinator_->getUISystem())
                            ui->handleInput(engine.getInputManager());
                    }}
                    break;

                case Phyxel::UI::ScreenState::Settings:
                    // Settings is now the data-driven "settings:*" UISystem overlay
                    // loaded + driven by the reconcile above (no ImGui). Standard
                    // Graphics/Audio/Controls + keybinding rebind (keybindings
                    // sub-panel, onRebindKey), brightness, invert-Y, AI settings.
                    // Changes apply live + save on Back. (docs/HudSystem.md §11a.)
                    break;

                default:
                    break;
                }}

                // Dialogue UI is now FULLY data-driven (no ImGui): standard trees use
                // the hud_dialogue panel; AI conversations use the hud_ai_dialogue panel
                // (history + text field, wired by setupAIDialogue). During an AI
                // conversation, drive UISystem input so the text field captures typed
                // characters + Enter. (docs/HudSystem.md §11a.)
                if (dialogueSystem_ && dialogueSystem_->isActive() &&
                    dialogueSystem_->isAIConversation() && renderCoordinator_) {{
                    if (auto* ui = renderCoordinator_->getUISystem())
                        ui->handleInput(engine.getInputManager());
                }}

                // Speech bubbles + "[E] Interact" prompt: data-driven world-anchored
                // labels on the UISystem (no ImGui). Project each world position to
                // screen and queue a label; the UISystem draws them in
                // renderCoordinator_->render() below. Only while actively PLAYING —
                // not while paused/menus (the pause overlay suppresses the HUD; world
                // prompts must go too — feedback #11). (docs/HudSystem.md §11a.)
                if (state == Phyxel::UI::ScreenState::Playing && renderCoordinator_) {{
                    if (auto* ui = renderCoordinator_->getUISystem()) {{
                        // G-148: per-frame HOVER for HUD tooltips. handleInput is NOT called
                        // while playing (the HUD would eat gameplay keys and clicks), so
                        // without this nothing ever updates hover and the icon-only action
                        // bar could never tell you what its icons are. Hover consumes
                        // nothing. Cursor from the message-fed cache, like the click path.
                        //
                        // G-150: while the ABILITIES PANEL is open, drive the FULL input
                        // pass instead - a drag needs press, move and release, which hover
                        // alone cannot see. The HUD eating input is fine and expected in
                        // that window: the player opened a panel to rearrange things.
                        if (spellbookOpen_) {{
                            ui->handleInput(engine.getInputManager());
                        }} else if (auto* hin = engine.getInputManager()) {{
                            double hx = 0.0, hy = 0.0;
                            hin->getCurrentMousePosition(hx, hy);
                            ui->hoverRealPointer({{static_cast<float>(hx), static_cast<float>(hy)}});
                        }}
                        auto* win = engine.getWindowManager();
                        float sw = win ? static_cast<float>(win->getWidth()) : 1280.0f;
                        float sh = win ? static_cast<float>(win->getHeight()) : 720.0f;
                        // ABSOLUTE view, not the cached RENDER view: the render
                        // matrix is camera-relative (eye at origin) for float
                        // precision, so projecting absolute world positions
                        // through it puts everything behind the camera and
                        // every world overlay silently vanishes. This affected
                        // speech bubbles and the "[E] Interact" prompt too.
                        const glm::mat4 view = renderCoordinator_->getWorldViewMatrix();
                        const auto& proj = renderCoordinator_->getCachedProjectionMatrix();
                        glm::vec2 sp;
                        if (worldOverlaysVisible_ && speechBubbleManager_) {{
                            for (const auto& b : speechBubbleManager_->getBubbles()) {{
                                glm::vec3 wp = speechBubbleManager_->getBubbleWorldPosition(b);
                                float op = speechBubbleManager_->getBubbleOpacity(b);
                                if (Phyxel::UI::UISystem::worldToScreen(wp, view, proj, sw, sh, sp))
                                    ui->addWorldLabel(sp, b.text, glm::vec4(1.0f, 1.0f, 1.0f, op), 0.85f * op);
                            }}
                        }}
                        // No interact prompts during combat (G-120): the fight's plates and
                        // readouts own that space, and E/F do nothing useful mid-encounter.
                        if (worldOverlaysVisible_ && interactionManager_ && interactionManager_->shouldShowPrompt() &&
                            !combatDirector_.inCombat() &&
                            (!dialogueSystem_ || !dialogueSystem_->isActive())) {{
                            auto* npc = interactionManager_->getNearestInteractableNPC();
                            std::string txt = interactionManager_->getActivePromptText();
                            // The prompt names the BOUND interact key (F under the WoW scheme,
                            // E otherwise) - a hardcoded "[E]" lied after rebinding.
                            const std::string keyName = "[" + Phyxel::Core::keyToString(
                                engine_ && engine_->getInputManager() ? engine_->getInputManager()->getActionKey("Interact") : GLFW_KEY_E) + "]";
                            if (txt.empty()) txt = keyName + " Interact";
                            else if (auto pos = txt.find("[E]"); pos != std::string::npos) txt.replace(pos, 3, keyName);
                            else if (txt[0] != '[') txt = keyName + " " + txt;
                            txt = std::string(interactionManager_->isTargetLocked() ? "◆ " : "◇ ") + txt;
                            // NPC prompts stack over the nameplate. Placed-object prompts use
                            // the handler's actual interaction point (doors used to be usable
                            // by E but had no visible prompt because this block required an NPC).
                            const glm::vec3 promptWorld = npc
                                ? npc->getPosition() + glm::vec3(0.0f, 2.15f, 0.0f)
                                : interactionManager_->getActivePromptWorldPos();
                            if (Phyxel::UI::UISystem::worldToScreen(promptWorld, view, proj, sw, sh, sp)) {{
                                sp.y -= npc ? 62.0f : 24.0f;
                                ui->addWorldLabel(sp, txt, glm::vec4(1.0f, 1.0f, 0.6f, 1.0f), 0.8f);
                            }}
                        }}

                        // COMBAT NAMEPLATES: name + health bar over every
                        // combatant, a targeting readout (AC / hit chance /
                        // reach) on the one under the cursor, and a selection
                        // bracket on the current target. The tactical view
                        // shows figures; without these you cannot tell who is
                        // who, who is hurt, or who you are about to hit.
                        if (worldOverlaysVisible_ && combatDirector_.inCombat() &&
                            combatDirector_.mode() == Phyxel::Core::CombatMode::TurnBased &&
                            entityRegistry_) {{
                            const std::string sel = playerTurn_.selectedTarget();
                            const std::string hov = hoveredTarget_;
                            int npQueued = 0, npProjFail = 0, npNoEntity = 0;
                            for (const auto& p : combatDirector_.initiative().turnOrder()) {{
                                auto* e = entityRegistry_->getEntity(p.entityId);
                                if (!e) {{ ++npNoEntity; continue; }}
                                auto* hc = e->getHealthComponent();
                                if (hc && !hc->isAlive()) continue;
                                if (!Phyxel::UI::UISystem::worldToScreen(
                                        e->getPosition() + glm::vec3(0.0f, 2.15f, 0.0f),
                                        view, proj, sw, sh, sp)) {{ ++npProjFail; continue; }}

                                Phyxel::UI::UISystem::Nameplate np;
                                np.screenPos = sp;
                                // Strip the "npc_" prefix — players read names.
                                np.name = p.entityId.rfind("npc_", 0) == 0
                                              ? p.entityId.substr(4) : p.entityId;
                                np.hpFrac = (hc && hc->getMaxHealth() > 0.0f)
                                              ? hc->getHealth() / hc->getMaxHealth() : 1.0f;
                                np.hostile  = !p.isPlayer;
                                np.selected = (p.entityId == sel || p.entityId == hov);
                                // G-105 / G-120: the target ring the user asked for - "a bright animated circle on
                                // the ground". Drawn as 36 dots projected from a 0.55 m circle at the feet
                                // through the UI (the debug line pass never drew in the shipped build);
                                // the dots rotate and pulse. Gold = selected/hovered foe, blue = whoever acts.
                                {{
                                    const bool acting = (p.entityId == combatDirector_.initiative().currentEntityId());
                                    if (np.selected || acting) {{
                                    const float t = static_cast<float>(glfwGetTime());
                                    const float pulse = 0.65f + 0.35f * std::sin(t * 5.0f);
                                    const glm::vec4 col = np.selected ? glm::vec4(1.0f, 0.82f, 0.30f, pulse)
                                                                      : glm::vec4(0.55f, 0.80f, 1.0f, pulse * 0.8f);
                                    const glm::vec3 feet = e->getPosition() + glm::vec3(0.0f, 0.06f, 0.0f);
                                    // G-138: the ring reads as ON THE GROUND only if the body hides the
                                    // part of it that passes behind: a dot is dropped when the
                                    // camera->dot sight line crosses any combatant's body capsule
                                    // (its own included). The UI has no depth buffer; this is the test.
                                    const glm::vec3 camPos = glm::vec3(glm::inverse(view)[3]);
                                    std::vector<Phyxel::Utils::BodyCapsule> bodies;
                                    for (const auto& q : combatDirector_.initiative().turnOrder()) {{
                                        auto* qe = entityRegistry_ ? entityRegistry_->getEntity(q.entityId) : nullptr;
                                        const auto* qh = qe ? qe->getHealthComponent() : nullptr;
                                        if (qe && (!qh || qh->isAlive())) bodies.push_back({{qe->getPosition(), 1.8f, 0.3f}});
                                    }}
                                    for (int k2 = 0; k2 < 36; ++k2) {{
                                        const float a = glm::radians(k2 * 10.0f) + t * 1.2f;
                                        const glm::vec3 wp = feet + glm::vec3(std::cos(a), 0.0f, std::sin(a)) * 0.55f;
                                        bool hidden = false;
                                        for (const auto& bc : bodies)
                                            if (Phyxel::Utils::segmentHitsCapsule(camPos, wp, bc)) {{ hidden = true; break; }}
                                        if (hidden) continue;
                                        glm::vec2 dp;
                                        if (Phyxel::UI::UISystem::worldToScreen(wp, view, proj, sw, sh, dp))
                                            ui->addWorldMarker(dp, np.selected ? 5.0f : 4.0f, col);
                                    }}
                                    }}
                                }}
                                // Distance falloff so a far plate does not
                                // shout as loudly as the one in your face.
                                float d = playerCharacter_
                                    ? glm::length(e->getPosition() - playerCharacter_->getPosition())
                                    : 10.0f;
                                np.scale = glm::clamp(1.35f - d * 0.025f, 0.75f, 1.15f);
                                // Targeting readout on the hovered/selected foe.
                                if (!p.isPlayer && np.selected) {{
                                    const int pct = static_cast<int>(
                                        playerTurn_.hitChanceVs(p.entityId) * 100.0f);
                                    np.subtitle = "AC " + std::to_string(playerTurn_.targetAC(p.entityId)) +
                                                  "  " + std::to_string(pct) + "% to hit  " +
                                                  (playerTurn_.inReachOf(p.entityId) ? "[in reach]"
                                                                                     : "[out of reach]");
                                }}
                                ui->addNameplate(np);
                                ++npQueued;
                            }}
                            // Throttled diagnostic: if plates are invisible, this
                            // says whether they were queued at all and where the
                            // projection went (screen coords of the last one).
                            if (++nameplateDiagFrame_ % 120 == 0)
                                LOG_INFO("{class_name}",
                                         "nameplates: queued={{}} projFail={{}} noEntity={{}} lastPx=({{}},{{}}) screen={{}}x{{}}",
                                         npQueued, npProjFail, npNoEntity,
                                         static_cast<int>(sp.x), static_cast<int>(sp.y),
                                         static_cast<int>(sw), static_cast<int>(sh));
                        }}

                        // REAL-TIME NAMEPLATES. The block above walks the
                        // CombatDirector's initiative order, so it draws nothing
                        // in a real-time battle — there is no encounter and no
                        // turn order. The battle sim therefore never showed a
                        // single health bar, which is the one thing you actually
                        // need to read a 200-body melee: who is hurt, and which
                        // side they are on.
                        //
                        // Iterates live entities instead of initiative, and is
                        // bounded for BOTH cost and legibility: 400 plates is an
                        // unreadable wall of text, so only combatants within
                        // kRtPlateRange of the CAMERA (not the player — the sim
                        // camera is detached and flies free of it) get one, and
                        // names are dropped past kRtNameRange so distant ranks
                        // are bars only.
                        else if (worldOverlaysVisible_ && combatDirector_.inCombat() &&
                                 combatDirector_.mode() == Phyxel::Core::CombatMode::RealTime &&
                                 entityRegistry_ && engine_ && engine_->getCamera()) {{
                            constexpr float kRtPlateRange = 42.0f;   // bars within this
                            constexpr float kRtNameRange  = 20.0f;   // names within this
                            constexpr int   kRtPlateCap   = 80;      // hard cap, nearest-first
                            const glm::vec3 eye = engine_->getCamera()->getPosition();

                            // The id comes from the REGISTRY KEY — Scene::Entity has no
                            // getId(); the registry is what knows an entity's id.
                            struct RtPlate {{ float d; Phyxel::Scene::Entity* e; std::string id; }};
                            std::vector<RtPlate> near;
                            near.reserve(128);
                            // The local player already has the HUD health readout and is the
                            // camera's visual anchor. A plate over their own head obscures the
                            // third-person composition and adds no targeting information.
                            const auto* playerEnt =
                                static_cast<const Phyxel::Scene::Entity*>(playerCharacter_);
                            for (const char* type : {{"npc", "animated"}}) {{
                                for (const auto& [id, e] : entityRegistry_->getEntitiesByType(type)) {{
                                    if (!e) continue;
                                    if (e == playerEnt) continue;
                                    auto* hc = e->getHealthComponent();
                                    if (!hc || !hc->isAlive()) continue;   // dead men wear no plates
                                    const float d = glm::length(e->getPosition() - eye);
                                    if (d > kRtPlateRange) continue;
                                    near.push_back({{d, e, id}});
                                }}
                            }}
                            // Nearest-first, then cap: when a brawl overflows the
                            // budget the plates you keep are the ones you can see.
                            std::sort(near.begin(), near.end(),
                                      [](const RtPlate& a, const RtPlate& b) {{ return a.d < b.d; }});
                            if (static_cast<int>(near.size()) > kRtPlateCap)
                                near.resize(kRtPlateCap);

                            // Read the player's faction through the Entity base: the concrete
                            // character classes declare their own protected `faction` member,
                            // which shadows Entity::faction() at the derived type.
                            const std::string myFaction = playerEnt
                                ? playerEnt->faction() : std::string(Phyxel::Scene::Entity::kNeutralFaction);
                            int rtQueued = 0;
                            for (const auto& rp : near) {{
                                if (!Phyxel::UI::UISystem::worldToScreen(
                                        rp.e->getPosition() + glm::vec3(0.0f, 2.15f, 0.0f),
                                        view, proj, sw, sh, sp)) continue;
                                auto* hc = rp.e->getHealthComponent();
                                Phyxel::UI::UISystem::Nameplate np;
                                np.screenPos = sp;
                                if (rp.d <= kRtNameRange)
                                    np.name = rp.id.rfind("npc_", 0) == 0 ? rp.id.substr(4) : rp.id;
                                np.hpFrac = (hc && hc->getMaxHealth() > 0.0f)
                                              ? hc->getHealth() / hc->getMaxHealth() : 1.0f;
                                // Colour by SIDE, not by "is it an enemy of the
                                // camera": the spectator is neutral, so relative
                                // hostility would paint both armies the same.
                                np.hostile = rp.e->faction() != myFaction;
                                np.selected = (rp.id == hoveredTarget_ ||
                                               rp.id == realTimePlayerCombat_.selectedTarget());
                                if (np.selected) {{
                                    np.subtitle = realTimePlayerCombat_.paused()
                                        ? "PAUSED - queue attacks with F or click"
                                        : ("Action queue: " + std::to_string(realTimePlayerCombat_.queuedCount()));
                                }}
                                np.scale = glm::clamp(1.25f - rp.d * 0.018f, 0.6f, 1.1f);
                                ui->addNameplate(np);
                                ++rtQueued;
                            }}
                            if (++nameplateDiagFrame_ % 180 == 0)
                                LOG_INFO("{class_name}",
                                         "rt nameplates: queued={{}} inRange={{}} eye=({{}},{{}},{{}})",
                                         rtQueued, static_cast<int>(near.size()),
                                         static_cast<int>(eye.x), static_cast<int>(eye.y),
                                         static_cast<int>(eye.z));
                        }}
                    }}
                }}

                imgui->endFrame();
            }}

            if (renderCoordinator_) renderCoordinator_->render();
        }}

        // ── Editor-parity persistence + audio (StandaloneParityGaps.md §1) ──────

        // Settings widgets (slider / checkbox / dropdown / textinput / rebind carrying a "setting" key) read and
        // apply GameSettings live: the built-in settings screen and every menu scene (feedback 2026-12-27).
        void {class_name}::fillSettingsActions(Phyxel::UI::MenuActions& a) {{
        // Settings widgets read/apply GameSettings (changes apply live;
        // saved on Back). Standard set: Graphics / Audio / Controls.
        a.onGetSetting = [this](const std::string& k) -> float {{
            if (k == "fov")              return settings_.fov;
            if (k == "masterVolume")     return settings_.masterVolume;
            if (k == "musicVolume")      return settings_.musicVolume;
            if (k == "sfxVolume")        return settings_.sfxVolume;
            if (k == "voiceVolume")      return settings_.voiceVolume;
            if (k == "ambienceVolume")   return settings_.ambienceVolume;
            if (k == "movieVolume")      return settings_.movieVolume;
            if (k == "mouseSensitivity") return settings_.mouseSensitivity;
            if (k == "fullscreen")       return settings_.fullscreen ? 1.0f : 0.0f;
            if (k == "vsync")            return static_cast<float>(settings_.vsync);
            if (k == "resolution") {{
                if (settings_.resolutionWidth <= 1280) return 0.0f;
                if (settings_.resolutionWidth >= 1920) return 2.0f;
                return 1.0f;
            }}
            if (k == "brightness") return renderCoordinator_ ? renderCoordinator_->getAmbientLightStrength() : settings_.brightness;
            if (k == "invertY")    return settings_.invertY ? 1.0f : 0.0f;
            if (k == "shadows")    return settings_.shadows ? 1.0f : 0.0f;
            if (k == "grass")      return settings_.grass ? 1.0f : 0.0f;
            if (k == "swapMouseButtons") return settings_.swapMouseButtons ? 1.0f : 0.0f;
            if (k == "tutorials")        return settings_.tutorials ? 1.0f : 0.0f;
            if (k == "subtitles")        return settings_.subtitles ? 1.0f : 0.0f;
            if (k == "hideUnusableEquipment") return settings_.hideUnusableEquipment ? 1.0f : 0.0f;
            if (k == "resolutionWidth")  return static_cast<float>(settings_.resolutionWidth);
            if (k == "resolutionHeight") return static_cast<float>(settings_.resolutionHeight);
            if (k == "aiProvider") {{
                if (settings_.aiProvider == "openai") return 1.0f;
                if (settings_.aiProvider == "ollama") return 2.0f;
                return 0.0f;  // anthropic
            }}
            if (auto it = settings_.custom.find(k); it != settings_.custom.end()) return it->second;  // project-defined
            if (k.rfind("autoPause.", 0) == 0) return partyCommands_.autoPauseRule(k.substr(10)) ? 1.0f : 0.0f;
            if (settingDefaults_.contains(k) && settingDefaults_[k].is_number()) return settingDefaults_[k].get<float>();
            if (settingDefaults_.contains(k) && settingDefaults_[k].is_boolean()) return settingDefaults_[k].get<bool>() ? 1.0f : 0.0f;
            return 0.0f;
        }};
        a.onHasSetting = [this](const std::string& k) {{
            return Phyxel::Core::GameSettings::isEngineKey(k) || settings_.custom.count(k) > 0 || settingDefaults_.contains(k);
        }};
        a.onSetSetting = [this](const std::string& k, float v) {{
            auto* win = engine_ ? engine_->getWindowManager() : nullptr;
            auto* cam = engine_ ? engine_->getCamera() : nullptr;
            if (k == "fov")                   {{ settings_.fov = v; if (cam) cam->setZoom(v); }}
            else if (k == "masterVolume")     {{ settings_.masterVolume = v; applyAudioSettings(); }}
            else if (k == "musicVolume")      {{ settings_.musicVolume = v; applyAudioSettings(); }}
            else if (k == "sfxVolume")        {{ settings_.sfxVolume = v; applyAudioSettings(); }}
            else if (k == "voiceVolume")      {{ settings_.voiceVolume = v; applyAudioSettings(); }}
            else if (k == "ambienceVolume")   {{ settings_.ambienceVolume = v; applyAudioSettings(); }}
            else if (k == "movieVolume")      {{ settings_.movieVolume = v; applyAudioSettings(); }}
            else if (k == "mouseSensitivity") {{ settings_.mouseSensitivity = v; if (cam) cam->setMouseSensitivity(v); }}
            else if (k == "fullscreen")       {{ settings_.fullscreen = (v > 0.5f); if (win) win->setFullscreen(settings_.fullscreen); }}
            else if (k == "vsync") {{
                int mode = static_cast<int>(v + 0.5f);
                settings_.vsync = static_cast<Phyxel::Core::VSyncMode>(mode);
                auto* dev = engine_ ? engine_->getVulkanDevice() : nullptr;
                if (dev) {{
                    VkPresentModeKHR pm = VK_PRESENT_MODE_IMMEDIATE_KHR;
                    if (mode == 1) pm = VK_PRESENT_MODE_FIFO_KHR;
                    else if (mode == 2) pm = VK_PRESENT_MODE_MAILBOX_KHR;
                    dev->setPreferredPresentMode(pm);
                }}
            }}
            else if (k == "resolution") {{
                int idx = static_cast<int>(v + 0.5f);
                int w = 1600, h = 900;
                if (idx == 0) {{ w = 1280; h = 720; }}
                else if (idx == 2) {{ w = 1920; h = 1080; }}
                settings_.resolutionWidth = w; settings_.resolutionHeight = h;
                if (win) win->setSize(w, h);
            }}
            else if (k == "brightness") {{ settings_.brightness = v; if (renderCoordinator_) renderCoordinator_->setAmbientLightStrength(v); }}
            else if (k == "invertY")    {{ settings_.invertY = (v > 0.5f); auto* in = engine_ ? engine_->getInputManager() : nullptr; if (in) in->setInvertY(settings_.invertY); }}
            else if (k == "aiProvider") {{
                const char* provs[] = {{ "anthropic", "openai", "ollama" }};
                int idx = static_cast<int>(v + 0.5f); if (idx < 0 || idx > 2) idx = 0;
                settings_.aiProvider = provs[idx];
                {{ Phyxel::AI::LLMConfig cfg; cfg.provider = settings_.aiProvider; cfg.model = settings_.aiModel; cfg.apiKey = settings_.aiApiKey; if (aiConversationService_) aiConversationService_->setLLMConfig(cfg); }}
            }}
            else if (k == "shadows" || k == "grass" || k == "swapMouseButtons") {{
                (k == "shadows" ? settings_.shadows : k == "grass" ? settings_.grass : settings_.swapMouseButtons) = (v > 0.5f);
                applyPlayerDisplaySettings();
            }}
            else if (k == "tutorials") settings_.tutorials = (v > 0.5f);
            else if (k == "subtitles") {{ settings_.subtitles = (v > 0.5f); Phyxel::UI::setSubtitlesShown(settings_.subtitles); }}
            else if (k == "hideUnusableEquipment") settings_.hideUnusableEquipment = (v > 0.5f);
            else if (k == "resolutionWidth" || k == "resolutionHeight") {{
                (k == "resolutionWidth" ? settings_.resolutionWidth : settings_.resolutionHeight) =
                    std::max(k == "resolutionWidth" ? 640 : 480, static_cast<int>(v + 0.5f));
                if (win) win->setSize(settings_.resolutionWidth, settings_.resolutionHeight);
            }}
            else settings_.custom[k] = v;   // the game's own option (auto-level, autosave...): saved under "custom"
            if (k.rfind("autoPause.", 0) == 0) partyCommands_.setAutoPauseRule(k.substr(10), v > 0.5f);   // live policy
            // Saved now, like the editor, so an option survives quitting without Back; triggers can act on it.
            settings_.saveToFile("settings.json");
            triggers_.onEvent("setting_changed", {{{{"key", k}}, {{"value", v}}}});
        }};
        // String settings: AI model + API key (free-text fields).
        a.onGetSettingText = [this](const std::string& k) -> std::string {{
            if (k == "aiModel")  return settings_.aiModel;
            if (k == "aiApiKey") return settings_.aiApiKey;
            return std::string();
        }};
        a.onSetSettingText = [this](const std::string& k, const std::string& v) {{
            if (k == "aiModel")       settings_.aiModel = v;
            else if (k == "aiApiKey") settings_.aiApiKey = v;
            {{ Phyxel::AI::LLMConfig cfg; cfg.provider = settings_.aiProvider; cfg.model = settings_.aiModel; cfg.apiKey = settings_.aiApiKey; if (aiConversationService_) aiConversationService_->setLLMConfig(cfg); }}
        }};
        // Key capture, the live key labels, reset to defaults and staged Accept/Cancel: the module the editor
        // uses too (ui/KeybindingHud.h); it also refreshes this screen's "kb_<Action>" buttons.
        a.onRebindKey = [](const std::string& action) {{ Phyxel::UI::beginRebind(action); }};
        }}

        void {class_name}::applyPlayerDisplaySettings() {{
            Phyxel::Graphics::RenderCoordinator::s_worldShadowsEnabled = settings_.shadows;
            if (renderCoordinator_) {{
                renderCoordinator_->setGrassEnabled(settings_.grass);
                renderCoordinator_->setFoliageEnabled(settings_.grass);
            }}
            if (auto* in = engine_ ? engine_->getInputManager() : nullptr) in->setSwapMouseButtons(settings_.swapMouseButtons);
            Phyxel::UI::setSubtitlesShown(settings_.subtitles);
        }}

        void {class_name}::applyAudioSettings() {{
            auto* audio = engine_ ? engine_->getAudioSystem() : nullptr;
            if (!audio) return;
            audio->setChannelVolume(Phyxel::Core::AudioChannel::Master, settings_.masterVolume);
            audio->setChannelVolume(Phyxel::Core::AudioChannel::Music,  settings_.musicVolume);
            audio->setChannelVolume(Phyxel::Core::AudioChannel::SFX,    settings_.sfxVolume);
            audio->setChannelVolume(Phyxel::Core::AudioChannel::Voice,  settings_.voiceVolume);
            audio->setChannelVolume(Phyxel::Core::AudioChannel::Ambience, settings_.ambienceVolume);
            audio->setChannelVolume(Phyxel::Core::AudioChannel::Movie, settings_.movieVolume);
        }}

        // ── Facing (dialogue + combat juice) ────────────────────────────────────
        // Characters that talk or fight LOOK at each other. Convention matches
        // CharacterTurnBody: model faces +Z at yaw 0, yaw = atan2(dx, dz).

        void {class_name}::faceToward(Phyxel::Scene::AnimatedVoxelCharacter* ch, const glm::vec3& at) {{
            if (!ch) return;
            const glm::vec3 from = ch->getPosition();
            const float dx = at.x - from.x, dz = at.z - from.z;
            if (dx * dx + dz * dz < 0.01f) return;   // on top of each other — keep facing
            ch->setFacingYaw(std::atan2(dx, dz));
        }}

        // ====================================================================
        // DOCTRINE — how this game's officers decide (game-side policy)
        // ====================================================================
        // The engine owns squads, order propagation and the "officer is dead"
        // degradation; WHICH order gets issued is a game decision, so it lives
        // here. Swap this function and the same armies fight a different war.
        // ====================================================================
        // VISIBLE NPC WEAPONS
        // ====================================================================
        // game.json "weapon" named a damage/animation profile and nothing else,
        // so an entire army fought bare-handed while 22 weapon models sat in
        // resources/templates/weapons/. Ported from the editor's NPC held-item
        // path (Application.cpp): resolve the item, build a kinematic mesh,
        // attach it to the character's grip bone, then follow that bone.
        //
        // NOTE: no profile->id mapping here any more. GameDefinitionLoader
        // canonicalises the weapon name when it calls setWeapon(), so the id on
        // the behavior is ALREADY a real ItemRegistry id. A second mapping in
        // this file could drift from the engine's and produce the exact split
        // that caused fighters to carry swords while throwing punches: the
        // visible model resolved, the moveset did not.

        void {class_name}::installDoctrine() {{
            command_.setDecisionInterval(3.0f);
            command_.setDoctrine([](const Phyxel::AI::CommandStructure::SquadSituation& s) {{
                using Order = Phyxel::AI::CommandStructure::Order;
                const float strength = s.strength > 0
                    ? static_cast<float>(s.alive) / s.strength : 1.0f;

                // Shattered or badly bloodied: break off.
                if (strength <= 0.34f || s.healthFraction < 0.3f) return Order::FallBack;
                // Hurt but holding together: dig in and make them come.
                if (strength <= 0.6f || s.healthFraction < 0.55f) return Order::Hold;
                // Strong and the enemy is close: try to take them in the side.
                if (s.nearestEnemyDist < 26.0f && strength > 0.8f) return Order::Flank;
                return Order::Advance;
            }});
        }}

        // Per-frame command tick: build each squad's situation from live
        // entities, let the doctrine issue orders, and log the changes so a
        // battle's command decisions are readable after the fact.
        void {class_name}::updateCommand(float dt) {{
            if (!entityRegistry_) return;
            command_.update(dt,
                [this](const Phyxel::AI::CommandStructure::Squad& sq) {{
                    Phyxel::AI::CommandStructure::SquadSituation sit;
                    sit.strength = static_cast<int>(sq.members.size());
                    glm::vec3 sum(0.0f);
                    float hpSum = 0.0f;
                    for (const auto& id : sq.members) {{
                        auto* e = entityRegistry_->getEntity(id);
                        if (!e) continue;
                        auto* hc = e->getHealthComponent();
                        if (!hc || !hc->isAlive()) continue;
                        ++sit.alive;
                        sum += e->getPosition();
                        hpSum += (hc->getMaxHealth() > 0.0f)
                                     ? hc->getHealth() / hc->getMaxHealth() : 1.0f;
                    }}
                    if (sit.alive > 0) {{
                        sit.centre = sum / static_cast<float>(sit.alive);
                        sit.healthFraction = hpSum / sit.alive;
                    }}
                    // Nearest hostile + enemy centre of mass.
                    glm::vec3 esum(0.0f);
                    int ecount = 0;
                    for (const char* type : {{"animated", "npc"}}) {{
                        for (const auto& [id, e] : entityRegistry_->getEntitiesByType(type)) {{
                            if (!e) continue;
                            auto* hc = e->getHealthComponent();
                            if (!hc || !hc->isAlive()) continue;
                            if (e->faction() == sq.faction) continue;
                            if (e->faction() == Phyxel::Scene::Entity::kNeutralFaction) continue;
                            esum += e->getPosition(); ++ecount;
                            const float d = glm::length(e->getPosition() - sit.centre);
                            if (d < sit.nearestEnemyDist) sit.nearestEnemyDist = d;
                            if (d < 30.0f) ++sit.enemiesNear;
                        }}
                    }}
                    if (ecount > 0) sit.enemyCentre = esum / static_cast<float>(ecount);
                    return sit;
                }},
                [](const Phyxel::AI::CommandStructure::Squad& sq,
                   Phyxel::AI::CommandStructure::Order o) {{
                    LOG_INFO("Command", "squad '{{}}' ({{}}) -> {{}}", sq.id, sq.faction,
                             Phyxel::AI::CommandStructure::orderName(o));
                }});
        }}

        // ====================================================================
        // Behavior-tree ACTION VOCABULARY (game-side, no engine changes)
        // ====================================================================
        // These are the verbs this GAME offers to JSON-authored behavior trees.
        // They live here, not in the engine, which is the point: adding a new
        // kind of fighter should be a game-side edit (a ~2 minute build) or
        // pure data, never an engine rebuild.
        //
        // Author a behavior in game.json / a .bt.json file:
        //   {{"type":"Selector","children":[
        //      {{"type":"Action","action":"flee_below","hp":0.3}},
        //      {{"type":"Action","action":"keep_distance","range":14}},
        //      {{"type":"Action","action":"cast_at_enemy","spell":"fire_bolt",
        //        "cooldown":2.0,"damage":9}},
        //      {{"type":"Action","action":"charge_enemy","speed":1.0}}]}}
        void {class_name}::registerBehaviorActions() {{
            auto& reg = Phyxel::AI::BTActionRegistry::instance();

            // Nearest hostile (faction-aware) — the shared helper the verbs use.
            auto nearestFoe = [](Phyxel::AI::ActionContext& ctx) -> Phyxel::Scene::Entity* {{
                if (!ctx.entityRegistry || !ctx.self) return nullptr;
                Phyxel::Scene::Entity* best = nullptr;
                float bestD2 = 1e9f;
                for (const char* type : {{"animated", "npc"}}) {{
                    for (const auto& [id, e] : ctx.entityRegistry->getEntitiesByType(type)) {{
                        if (!e || e == ctx.self) continue;
                        auto* hc = e->getHealthComponent();
                        if (!hc || !hc->isAlive()) continue;
                        if (!ctx.self->hostileTo(*e)) continue;
                        const glm::vec3 d = e->getPosition() - ctx.self->getPosition();
                        const float d2 = d.x * d.x + d.z * d.z;
                        if (d2 < bestD2) {{ bestD2 = d2; best = e; }}
                    }}
                }}
                return best;
            }};
            auto charOf = [](Phyxel::Scene::Entity* e) -> Phyxel::Scene::AnimatedVoxelCharacter* {{
                if (auto* npc = dynamic_cast<Phyxel::Scene::NPCEntity*>(e)) return npc->getAnimatedCharacter();
                return dynamic_cast<Phyxel::Scene::AnimatedVoxelCharacter*>(e);
            }};

            // charge_enemy: close on the nearest foe and swing in reach.
            reg.add("charge_enemy", [nearestFoe, charOf](const nlohmann::json& p) {{
                const float speed = p.value("speed", 1.0f);
                const float reach = p.value("reach", 2.0f);
                return Phyxel::AI::makeAction("charge_enemy",
                    [nearestFoe, charOf, speed, reach](float, Phyxel::AI::ActionContext& ctx) {{
                        auto* foe = nearestFoe(ctx);
                        auto* me  = charOf(ctx.self);
                        if (!foe || !me) return Phyxel::AI::ActionStatus::Failure;
                        const glm::vec3 selfPos = ctx.self->getPosition();
                        const glm::vec3 foePos  = foe->getPosition();
                        glm::vec3 to = foePos - selfPos; to.y = 0.0f;
                        const float d = glm::length(to);
                        if (d > 1e-4f) me->setFacingYaw(std::atan2(to.x / d, to.z / d));

                        // A WALL BETWEEN US IS NOT A TARGET IN REACH. This used
                        // to be a bare distance test, so two fighters on
                        // opposite faces of a wall were each "within reach" of
                        // the other and both stood there swinging at stone —
                        // the thin-air punching — while a besieging horde
                        // stalled against a rampart instead of finding the gate.
                        const bool blocked =
                            ctx.chunkManager &&
                            !Phyxel::AI::TacticalSpace::canSee(*ctx.chunkManager, selfPos, foePos);

                        // Telemetry, because "the fix did nothing" and "the fix
                        // never ran" look identical from outside and have cost
                        // four measurement rounds. A null chunkManager here
                        // means every wall check silently no-ops.
                        {{
                            static int s_chargeTick = 0;
                            if ((++s_chargeTick % 600) == 0)
                                LOG_INFO("{class_name}",
                                         "charge_enemy: world={{}} blocked={{}} d={{}}",
                                         ctx.chunkManager ? "yes" : "NULL",
                                         blocked ? 1 : 0, static_cast<int>(d));
                        }}

                        if (d <= reach && !blocked) {{
                            me->setControlInput(0.0f, 0.0f, 0.0f);
                            me->lightAttack();
                        }} else if (blocked) {{
                            // Slide ALONG the obstacle rather than into it. No
                            // pathfinder is reachable from a BT action, so this
                            // is deliberately a local rule: skirting a wall
                            // finds a gate eventually, standing at it never does.
                            const glm::vec3 dir = (d > 1e-4f) ? to / d : glm::vec3(1, 0, 0);
                            const glm::vec3 side(-dir.z, 0.0f, dir.x);
                            const glm::vec3 slide = glm::normalize(dir * 0.35f + side * 0.94f);
                            me->setFacingYaw(std::atan2(slide.x, slide.z));
                            me->setControlInput(-speed, 0.0f, 0.0f);
                        }} else {{
                            me->setControlInput(-speed, 0.0f, 0.0f);
                        }}
                        return Phyxel::AI::ActionStatus::Running;
                    }});
            }});

            // keep_distance: hold a stand-off band from the nearest foe.
            reg.add("keep_distance", [nearestFoe, charOf](const nlohmann::json& p) {{
                const float want  = p.value("range", 12.0f);
                const float speed = p.value("speed", 0.8f);
                return Phyxel::AI::makeAction("keep_distance",
                    [nearestFoe, charOf, want, speed](float, Phyxel::AI::ActionContext& ctx) {{
                        auto* foe = nearestFoe(ctx);
                        auto* me  = charOf(ctx.self);
                        if (!foe || !me) return Phyxel::AI::ActionStatus::Failure;
                        glm::vec3 to = foe->getPosition() - ctx.self->getPosition(); to.y = 0.0f;
                        const float d = glm::length(to);
                        if (d > 1e-4f) me->setFacingYaw(std::atan2(to.x / d, to.z / d));
                        if (d < want * 0.6f)      me->setControlInput(speed, 0.0f, 0.0f);   // back off
                        else if (d > want * 1.2f) me->setControlInput(-speed, 0.0f, 0.0f);  // close in
                        else                      me->setControlInput(0.0f, 0.0f, 0.0f);
                        return Phyxel::AI::ActionStatus::Running;
                    }});
            }});

            // cast_at_enemy: throw a spell on a cooldown, through the game's
            // own cast visual + the damage funnel.
            reg.add("cast_at_enemy", [this, nearestFoe, charOf](const nlohmann::json& p) {{
                const std::string spell = p.value("spell", "fire_bolt");
                const float cooldown    = p.value("cooldown", 2.0f);
                const float damage      = p.value("damage", 8.0f);
                const float range       = p.value("range", 30.0f);
                auto timer = std::make_shared<float>(0.0f);
                return Phyxel::AI::makeAction("cast_at_enemy",
                    [this, nearestFoe, charOf, spell, cooldown, damage, range, timer]
                    (float dt, Phyxel::AI::ActionContext& ctx) {{
                        if (*timer > 0.0f) *timer -= dt;
                        auto* foe = nearestFoe(ctx);
                        if (!foe) return Phyxel::AI::ActionStatus::Failure;
                        const glm::vec3 selfPos = ctx.self->getPosition();
                        const glm::vec3 foePos  = foe->getPosition();
                        glm::vec3 to = foePos - selfPos; to.y = 0.0f;
                        const float d = glm::length(to);
                        if (d > range) return Phyxel::AI::ActionStatus::Failure;

                        // WALLS STOP SPELLS. This was a bare distance test, so
                        // an archer sealed behind a rampart shot attackers
                        // straight through the stonework. Returning Failure (not
                        // Running) lets the Selector fall through to the next
                        // child — the caster repositions instead of standing
                        // there discharging into a wall.
                        if (ctx.chunkManager &&
                            !Phyxel::AI::TacticalSpace::canSee(*ctx.chunkManager, selfPos, foePos))
                            return Phyxel::AI::ActionStatus::Failure;

                        if (auto* me = charOf(ctx.self))
                            if (d > 1e-4f) me->setFacingYaw(std::atan2(to.x / d, to.z / d));
                        if (*timer <= 0.0f) {{
                            *timer = cooldown;
                            const std::string tid = ctx.entityRegistry
                                ? ctx.entityRegistry->getEntityId(foe) : std::string();
                            const std::string sid = ctx.selfId;
                            const glm::vec3 tp = foe->getPosition();
                            playCastVisualFor(charOf(ctx.self), spell, tp,
                                [this, foe, tid, sid, damage]() {{
                                    if (combatSystem_)
                                        combatSystem_->applyDamage(foe, tid, damage, sid,
                                                                   Phyxel::Core::DamageType::Fire);
                                }});
                        }}
                        return Phyxel::AI::ActionStatus::Running;
                    }});
            }});

            // flee_below: run from the nearest foe under an hp fraction.
            reg.add("flee_below", [nearestFoe, charOf](const nlohmann::json& p) {{
                const float frac  = p.value("hp", 0.3f);
                const float speed = p.value("speed", 1.0f);
                return Phyxel::AI::makeAction("flee_below",
                    [nearestFoe, charOf, frac, speed](float, Phyxel::AI::ActionContext& ctx) {{
                        auto* hc = ctx.self ? ctx.self->getHealthComponent() : nullptr;
                        if (!hc || hc->getMaxHealth() <= 0.0f) return Phyxel::AI::ActionStatus::Failure;
                        if (hc->getHealth() / hc->getMaxHealth() >= frac)
                            return Phyxel::AI::ActionStatus::Failure;   // not afraid yet
                        auto* foe = nearestFoe(ctx);
                        auto* me  = charOf(ctx.self);
                        if (!foe || !me) return Phyxel::AI::ActionStatus::Failure;
                        glm::vec3 away = ctx.self->getPosition() - foe->getPosition(); away.y = 0.0f;
                        const float d = glm::length(away);
                        if (d > 1e-4f) me->setFacingYaw(std::atan2(away.x / d, away.z / d));
                        me->setControlInput(-speed, 0.0f, 0.0f);
                        return Phyxel::AI::ActionStatus::Running;
                    }});
            }});

            LOG_INFO("{class_name}", "Behavior actions registered: {{}}",
                     static_cast<int>(reg.names().size()));
        }}

        // Arm/disarm a spellbar spell. The armed slot glows ember through the
        // per-element bg override; everything else reverts to the theme.
        // Refuses to arm a spell that can't be cast (no slots / not prepared),
        // reading the SAME castBlockedReason the cast path enforces.
        void {class_name}::setArmedSpell(const std::string& id) {{
            if (!id.empty()) {{
                const std::string why = playerTurn_.castBlockedReason(id);
                // "action spent" / "not your turn" are turn-flow states, not
                // spell states — arming ahead of your turn is fine.
                if (why == "no slots" || why == "not prepared" || why == "not known" ||
                    why == "unknown spell") {{
                    LOG_INFO("{class_name}", "Cannot arm '{{}}': {{}}", id, why);
                    refreshSpellbar();
                    return;
                }}
            }}
            armedSpell_ = id;
            if (!id.empty()) LOG_INFO("{class_name}", "Spell armed: '{{}}'", id);
            refreshSpellbar();
        }}

        // ── UNIFIED ACTION BAR (G-150) ──────────────────────────────────────
        // Fire whatever slot `slot` holds. One path for a click and for the keybind, so
        // the two can never drift apart.
        bool {class_name}::fireActionSlot(int slot) {{
            const auto& sl = playerProfile_.actionBar.at(slot);
            if (sl.empty()) return false;
            using K = Phyxel::Core::ActionSlot::Kind;
            if (sl.kind == K::Action && sl.id == "attack") {{
                if (combatDirector_.mode() == Phyxel::Core::CombatMode::RealTime) {{
                    std::string target = !hoveredTarget_.empty() ? hoveredTarget_
                        : realTimePlayerCombat_.selectedTarget();
                    if (target.empty()) target = realTimePlayerCombat_.nearestEnemy();
                    const bool ok = partyCommands_.queueSelected(
                        Phyxel::Core::PartyCommandController::ActionType::Attack, "", target);
                    LOG_INFO("ActionBar", "Action bar slot {{}}: real-time Attack -> '{{}}' ({{}})",
                             slot, target, ok ? "queued" : "refused");
                    return ok;
                }}
                std::string tgt = playerTurn_.selectedTarget();
                if (tgt.empty()) tgt = hoveredTarget_;
                if (tgt.empty()) {{
                    LOG_INFO("ActionBar", "Action bar: Attack with no target selected");
                    return false;
                }}
                playerTurn_.setSelectedTarget(tgt);
                const bool ok = playerTurn_.requestAttack(tgt);
                LOG_INFO("ActionBar", "Action bar slot {{}}: Attack -> '{{}}' ({{}})",
                         slot, tgt, ok ? "ok" : "refused");
                return ok;
            }}
            if (sl.kind == K::Action && sl.id == "end_turn") {{
                playerTurn_.endTurn();
                LOG_INFO("ActionBar", "Action bar slot {{}}: End Turn", slot);
                return true;
            }}
            if (sl.kind == K::Spell) {{
                setArmedSpell(armedSpell_ == sl.id ? "" : sl.id);
                return true;
            }}
            // Assignable and saved, but nothing can fire it yet - said out loud rather
            // than failing silently (docs/archive/game-production/RavenmereGapLedger.md G-151).
            LOG_INFO("ActionBar", "Action bar slot {{}} holds item '{{}}' - items cannot be used yet",
                     slot, sl.id);
            return false;
        }}

        // First-run layout. Runs only while the bar has NEVER been arranged: once the
        // player touches it, the arrangement is theirs and is never rewritten - otherwise
        // clearing your last slot would silently refill the whole bar.
        void {class_name}::ensureDefaultActionBar() {{
            auto& bar = playerProfile_.actionBar;
            if (!bar.isDefault()) return;
            using K = Phyxel::Core::ActionSlot::Kind;
            const int last = Phyxel::Core::ActionBar::SLOT_COUNT - 1;
            bar.assign(0, K::Action, "attack");
            int next = 1;
            for (const auto& sid : playerSpells_) {{
                if (next >= last) break;            // keep the last slot for End Turn
                bar.assign(next++, K::Spell, sid);
            }}
            bar.assign(last, K::Action, "end_turn");
            LOG_INFO("ActionBar", "Default action bar laid out ({{}} of {{}} slots filled)",
                     bar.filledCount(), Phyxel::Core::ActionBar::SLOT_COUNT);
        }}

        // A drag landed. The record is the DROP TARGET's row (or an empty one when the
        // drag was released over nothing), carrying "_drag" = what was picked up.
        void {class_name}::onActionBarDrop(const Phyxel::UI::HudRecord& r) {{
            const auto dragIt = r.texts.find("_drag");
            if (dragIt == r.texts.end() || dragIt->second.empty()) return;
            const std::string drag = dragIt->second;
            const auto dropIt = r.texts.find("_drop");
            const bool onTarget = dropIt != r.texts.end() && dropIt->second == "target";
            const auto slotIt = r.floats.find("slot");
            const int to = slotIt != r.floats.end() ? static_cast<int>(slotIt->second) : -1;

            auto& bar = playerProfile_.actionBar;
            bool changed = false;
            if (drag.rfind("slot:", 0) == 0) {{
                const int from = std::atoi(drag.c_str() + 5);
                // Released off the bar entirely: that is how you clear a slot.
                if (!onTarget)      changed = bar.clear(from);
                else if (to != from) changed = bar.swap(from, to);
            }} else if (onTarget) {{
                const auto colon = drag.find(':');
                if (colon != std::string::npos) {{
                    changed = bar.assign(to,
                                         Phyxel::Core::ActionSlot::kindFromString(drag.substr(0, colon)),
                                         drag.substr(colon + 1));
                }}
            }}
            if (changed) {{
                LOG_INFO("ActionBar", "Bar drop: '{{}}' -> slot {{}} ({{}})",
                         drag, to, onTarget ? "assigned" : "cleared");
                savePlayerProfile();   // the arrangement is worthless if it does not persist
            }}
        }}

        // Repaint the spellbar from live state: armed = ember, out-of-slots =
        // dimmed + disabled, and each leveled spell shows its remaining slots.
        void {class_name}::refreshSpellbar() {{
            if (!renderCoordinator_) return;
            auto* uisys = renderCoordinator_->getUISystem();
            if (!uisys) return;
            auto* bar = uisys->getScreen("hud_spellbar");
            if (!bar) return;
            for (const auto& sid : playerSpells_) {{
                auto* w = bar->findChild("spell_" + sid);
                auto* b = w ? dynamic_cast<Phyxel::UI::UIButton*>(w) : nullptr;
                if (!b) continue;
                const auto* sd = Phyxel::Core::SpellRegistry::instance().getSpell(sid);
                const std::string why = playerTurn_.castBlockedReason(sid);
                const bool depleted = (why == "no slots" || why == "not prepared");
                std::string label = sd ? sd->name : sid;
                if (sd && !sd->isCantrip()) {{
                    const int lvl = sd->level;
                    const int left = (lvl >= 1 && lvl <= Phyxel::Core::SpellSlots::MAX_SPELL_LEVEL)
                                         ? playerCaster_.slots().remaining[lvl - 1] : 0;
                    label += " (" + std::to_string(left) + ")";   // remaining slots
                }}
                b->text = label;
                b->enabled = !depleted;
                b->customBg = (sid == armedSpell_ && !armedSpell_.empty())
                                  ? glm::vec4(0.85f, 0.55f, 0.20f, 1.0f)
                                  : glm::vec4(0.0f);
            }}
        }}

        // Cast visual for the player's spells: cast animation (SpellAnimMapper
        // family plan) + spell VFX, with damage/heal applied at the RELEASE
        // frame. Mirrors the editor host (Application::playCastVisual) so a
        // spell looks the same shipped as it does in the editor. Falls back to
        // immediate VFX+resolution when no animation plan is available.
        void {class_name}::playCastVisual(const std::string& spellId,
                                          const glm::vec3& targetPos,
                                          std::function<void()> onRelease) {{
            playCastVisualFor(playerCharacter_, spellId, targetPos, std::move(onRelease));
        }}

        void {class_name}::playCastVisualFor(Phyxel::Scene::AnimatedVoxelCharacter* caster,
                                             const std::string& spellId,
                                             const glm::vec3& targetPos,
                                             std::function<void()> onRelease) {{
            glm::vec3 origin = caster ? caster->getPosition() + glm::vec3(0.0f, 1.4f, 0.0f)
                                      : targetPos;
            Phyxel::VfxSpellModifiers mods;
            Phyxel::VfxCastContext ctx;
            ctx.caster = origin;
            ctx.targets.push_back(targetPos);
            auto fire = [this, spellId, mods, ctx, onRelease, targetPos]() {{
                auto* d = renderCoordinator_ ? renderCoordinator_->getVfxDirector() : nullptr;
                if (d) d->cast(Phyxel::resolveSpellVfx(spellId, mods), ctx);
                // Spell impact on the WORLD (DebrisInteractionPlan Phase 5): a damaging spell
                // blasts the voxels it lands on into GPU debris and pushes debris already lying
                // there - the same DamageSystem the editor's spells use. Size/energy from the
                // spell (DebrisRuntime::spellBlast); game.json debris.spellsBreakVoxels=false
                // turns it off.
                if (debrisSpellsBreak_) {{
                    if (const auto* sd = Phyxel::Core::SpellRegistry::instance().getSpell(spellId)) {{
                        const auto b = Phyxel::DebrisRuntime::spellBlast(*sd);
                        if (b.blast) debris().applyDamage(targetPos, b.radius, b.energy);
                    }}
                }}
                if (onRelease) onRelease();
            }};
            bool animated = false;
            if (caster) {{
                auto& reg = Phyxel::Core::SpellRegistry::instance();
                auto& mapper = Phyxel::Core::SpellAnimMapper::instance();
                if (!mapper.isLoaded())
                    mapper.loadConfig("resources/spells/anim/spell_anim_families.json");
                const auto* def = reg.getSpell(spellId);
                if (def && mapper.isLoaded()) {{
                    auto plan = mapper.resolve(*def, 2, [caster](const std::string& clip) {{
                        for (const auto& c : caster->getAnimationClips())
                            if (c.name == clip) return c.duration;
                        return 0.0f;
                    }});
                    if (plan.valid) {{
                        std::vector<Phyxel::Scene::AnimatedVoxelCharacter::CastSegment> segs;
                        for (const auto& s : plan.segments) segs.push_back({{s.clip, s.speed, s.loops}});
                        glm::vec3 dd = targetPos - caster->getPosition();
                        if (glm::length(glm::vec2(dd.x, dd.z)) > 0.01f)
                            caster->setFacingYaw(std::atan2(dd.x, dd.z));
                        caster->setOnCastRelease(fire);
                        animated = caster->castSpell(segs);
                    }}
                }}
            }}
            if (!animated) fire();   // fallback: immediate VFX + resolution
        }}

        Phyxel::Scene::AnimatedVoxelCharacter* {class_name}::characterOf(const std::string& entityId) {{
            if (!entityRegistry_) return nullptr;
            auto* e = entityRegistry_->getEntity(entityId);
            if (!e) return nullptr;
            if (auto* npc = dynamic_cast<Phyxel::Scene::NPCEntity*>(e)) return npc->getAnimatedCharacter();
            return dynamic_cast<Phyxel::Scene::AnimatedVoxelCharacter*>(e);
        }}

        bool {class_name}::fireRangedWeapon(const std::string& sourceId,
                                             const std::string& weaponId,
                                             const std::string& targetId) {{
            if (!rangedWeapons_ || !entityRegistry_) return false;
            // One shot implementation with the editor (RangedWeaponHost::fire): travel, damage, muzzle flash and the
            // weapon's authored presentation (muzzleFlash / impact / projectileVisible). Only the muzzle lookup is
            // this game's: the player's held model or the NPC's.
            auto* vfx = renderCoordinator_ ? renderCoordinator_->getVfxSystem() : nullptr;
            auto* sound = combatSystem_ ? combatSystem_->getSoundRegistry() : nullptr;
            return Phyxel::Core::RangedWeaponHost::fire(*rangedWeapons_, *entityRegistry_, vfx, sound,
                sourceId, weaponId, targetId,
                [this, sourceId](const glm::vec3& anchor, glm::vec3& origin) {{
                    if (sourceId == "player" && playerHeldItem_) return playerHeldItem_->worldPoint(anchor, origin);
                    std::string npcName = sourceId;
                    if (npcName.rfind("npc_", 0) == 0) npcName.erase(0, 4);
                    return npcHeldItems_ ? npcHeldItems_->heldWorldPoint(npcName, anchor, origin) : false;
                }});
        }}

        void {class_name}::faceCombatants() {{
            const auto& order = combatDirector_.initiative().turnOrder();
            for (const auto& me : order) {{
                auto* meCh = characterOf(me.entityId);
                if (!meCh) continue;
                float bestD2 = 1e30f;
                const Phyxel::Scene::AnimatedVoxelCharacter* target = nullptr;
                for (const auto& other : order) {{
                    if (other.isPlayer == me.isPlayer) continue;   // face the OPPOSING side
                    auto* oCh = characterOf(other.entityId);
                    if (!oCh) continue;
                    const glm::vec3 d = oCh->getPosition() - meCh->getPosition();
                    const float d2 = d.x * d.x + d.z * d.z;
                    if (d2 < bestD2) {{ bestD2 = d2; target = oCh; }}
                }}
                if (target) faceToward(meCh, target->getPosition());
            }}
        }}

        void {class_name}::grantXP(int xp, const char* why) {{
            if (playerSheet_.classes.empty()) return;   // no progression authored
            Phyxel::Core::PlayerProgression::Events ev;
            std::string err;
            if (!Phyxel::Core::PlayerProgression::awardXp(playerSheet_, xp, progressionAutoLevel_, &ev, &err)) return;
            LOG_INFO("{class_name}", "+{{}} XP ({{}}) — total {{}} XP, level {{}}",
                     xp, why, playerSheet_.experiencePoints, playerSheet_.totalLevel());
            emitProgressionEvents(ev);
        }}

        void {class_name}::emitProgressionEvents(const Phyxel::Core::PlayerProgression::Events& ev) {{
            for (const auto& [name, data] : ev) {{
                if (name == "player_level_up") LOG_INFO("{class_name}", "LEVEL UP! -> {{}}", playerSheet_.totalLevel());
                triggers_.onEvent(name, data);
            }}
        }}

        bool {class_name}::equipPlayerItem(const std::string& itemId) {{
            if (!inventory_.hasItem(itemId)) return false;
            const auto* item = Phyxel::Core::ItemRegistry::instance().getItem(itemId);
            if (!item || (item->type != Phyxel::Core::ItemType::Weapon &&
                          item->equipSlot != Phyxel::Core::EquipSlot::MainHand))
                return false;
            // The weapon's `requires` (docs/WeaponProperties.md W4): refused with every unmet requirement named.
            {{
                const auto rq = Phyxel::Core::checkItemRequirements(itemId, playerCharacter_, &playerSheet_);
                if (rq.refuse) {{
                    std::string why;
                    for (const auto& u : rq.unmet) why += (why.empty() ? "" : "; ") + u;
                    LOG_WARN("{class_name}", "Player cannot wield '{{}}': {{}}", itemId, why);
                    triggers_.onEvent("player_equip_refused", {{{{"item", itemId}}, {{"unmet", rq.unmet}}}});
                    return false;
                }}
            }}
            playerWeaponId_ = itemId;
            if (playerHeldItem_) playerHeldItem_->setItem(playerWeaponId_);
            triggers_.onEvent("player_equipped_item", {{{{"item", itemId}}}});
            savePlayerProfile();
            LOG_INFO("{class_name}", "Player equipped '{{}}' from inventory", itemId);
            return true;
        }}

        void {class_name}::savePlayerProfile() {{
            auto* cm = engine_ ? engine_->getChunkManager() : nullptr;
            auto* ws = cm ? cm->m_streamingManager.getWorldStorage() : nullptr;
            if (!ws || !ws->getDb()) {{
                LOG_WARN("{class_name}", "savePlayerProfile: no world database open");
                return;
            }}
            if (hasGameplayCameraPose_) {{
                playerProfile_.cameraPosition = lastGameplayCameraPosition_;
                playerProfile_.cameraYaw      = lastGameplayCameraYaw_;
                playerProfile_.cameraPitch    = lastGameplayCameraPitch_;
            }} else if (!cameraDetached()) {{
                // Direct boots normally capture a rig pose on their first frame.
                // Keep this fallback for hosts that save before their first update,
                // but never substitute a detached menu/harness/cinematic view.
                if (auto* cam = engine_->getCamera()) {{
                    playerProfile_.cameraPosition = cam->getPosition();
                    playerProfile_.cameraYaw      = cam->getYaw();
                    playerProfile_.cameraPitch    = cam->getPitch();
                }}
            }}
            if (auto* hc = playerCharacter_ ? playerCharacter_->getHealthComponent() : nullptr) {{
                playerProfile_.health    = hc->getHealth();
                playerProfile_.maxHealth = hc->getMaxHealth();
            }}
            if (!playerSheet_.classes.empty()) {{
                playerProfile_.xp    = playerSheet_.experiencePoints;
                playerProfile_.level = playerSheet_.totalLevel();
            }}
            playerProfile_.inventoryData = inventory_.toJson();
            playerProfile_.equipmentData = playerArmor_.toJson();
            playerProfile_.storyData = storyEngine_ ? storyEngine_->saveState() : nlohmann::json();
            playerProfile_.objectiveData = objectiveTracker_.toJson();
            playerProfile_.firedTriggers = triggers_.firedOnceIds();
            {{
                auto* sm = engine_ ? engine_->getSceneManager() : nullptr;
                playerProfile_.sceneId = sm ? sm->getActiveSceneId() : std::string();
            }}
            playerProfile_.containerData = lootContainers_.toJson();
            playerProfile_.fixtureData = worldFixtures_.stateJson();
            playerProfile_.equippedMainHand = playerWeaponId_;
            playerProfile_.currencyData = {{{{"cp", wallet_.copper}}, {{"sp", wallet_.silver}}, {{"ep", wallet_.electrum}}, {{"gp", wallet_.gold}}, {{"pp", wallet_.platinum}}}};
            if (playerProfile_.saveToDb(ws->getDb())) {{
                LOG_INFO("{class_name}", "Player profile saved (player_state table)");
            }} else {{
                LOG_WARN("{class_name}", "Player profile save FAILED");
            }}
        }}

        nlohmann::json {class_name}::writeSaveSlot(const std::string& slot, const std::string& name) {{
            const std::string pd = Phyxel::Core::AssetManager::instance().projectDir();
            auto* sm = engine_ ? engine_->getSceneManager() : nullptr;
            const auto* sc = sm ? sm->getActiveScene() : nullptr;
            char when[32] = {{0}};
            {{
                const std::time_t t = std::time(nullptr);
                std::tm tmv{{}};
                localtime_s(&tmv, &t);
                std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tmv);
            }}
            nlohmann::json meta = {{{{"name", name.empty() ? slot : name}}, {{"scene", playerProfile_.sceneId}},
                                   {{"scene_name", sc ? sc->name : std::string()}},
                                   {{"playtime_s", static_cast<double>(elapsed_)}}, {{"saved_at", std::string(when)}}}};
            std::string err;
            if (!Phyxel::Core::SaveSlots::write(pd, slot, meta, playerProfile_.toJson(), &err)) return {{{{"error", err}}}};
            meta["slot"] = slot;
            triggers_.onEvent("save_slot_written", meta);
            return {{{{"success", true}}, {{"slot", meta}}}};
        }}

        nlohmann::json {class_name}::loadSaveSlot(const std::string& slotOrIndex) {{
            const std::string pd = Phyxel::Core::AssetManager::instance().projectDir();
            const std::string slot = Phyxel::Core::SaveSlots::resolve(pd, slotOrIndex);
            auto doc = Phyxel::Core::SaveSlots::read(pd, slot);
            if (!doc) return {{{{"error", "no save slot '" + slot + "'"}}}};
            Phyxel::Core::PlayerProfile p;
            p.fromJson((*doc)["profile"]);
            auto* sm = engine_ ? engine_->getSceneManager() : nullptr;
            const std::string active = sm ? sm->getActiveSceneId() : std::string();
            // Consumed once:true triggers stay consumed (marked as the scene registers them, before game_started).
            triggers_.presetFired(p.firedTriggers);
            if (sm && !p.sceneId.empty() && p.sceneId != active && sm->findScene(p.sceneId)) {{
                pendingSlotLoad_ = slot;
                sm->transitionTo(p.sceneId);
                return {{{{"success", true}}, {{"pending", true}}, {{"slot", slot}}, {{"scene", p.sceneId}}}};
            }}
            auto* cm = engine_ ? engine_->getChunkManager() : nullptr;
            auto* ws = cm ? cm->m_streamingManager.getWorldStorage() : nullptr;
            if (!ws || !ws->getDb() || !p.saveToDb(ws->getDb())) return {{{{"error", "no world database to load the slot into"}}}};
            if (!loadPlayerProfile()) return {{{{"error", "the slot did not load"}}}};
            triggers_.clearPresetFired();
            triggers_.onEvent("save_loaded", {{{{"slot", slot}}, {{"scene", p.sceneId}}}});
            return {{{{"success", true}}, {{"loaded", true}}, {{"slot", slot}}}};
        }}

        bool {class_name}::loadPlayerProfile() {{
            auto* cm = engine_ ? engine_->getChunkManager() : nullptr;
            auto* ws = cm ? cm->m_streamingManager.getWorldStorage() : nullptr;
            if (!ws || !ws->getDb()) return false;
            if (!playerProfile_.loadFromDb(ws->getDb())) return false;
            if (auto* cam = engine_->getCamera()) {{
                cam->setPosition(playerProfile_.cameraPosition);
                cam->setYaw(playerProfile_.cameraYaw);
                cam->setPitch(playerProfile_.cameraPitch);
            }}
            if (auto* hc = playerCharacter_ ? playerCharacter_->getHealthComponent() : nullptr) {{
                hc->setMaxHealth(playerProfile_.maxHealth);
                hc->setHealth(playerProfile_.health);
            }}
            if (!playerProfile_.inventoryData.is_null() && !playerProfile_.inventoryData.empty())
                inventory_.fromJson(playerProfile_.inventoryData);
            playerArmor_.clear();
            playerArmor_.fromJson(playerProfile_.equipmentData);
            if (!playerProfile_.containerData.is_null() && !playerProfile_.containerData.empty())
                lootContainers_.fromJson(playerProfile_.containerData);
            worldFixtures_.applyState(playerProfile_.fixtureData);
            if (storyEngine_ && playerProfile_.storyData.is_object()) storyEngine_->loadState(playerProfile_.storyData);
            if (playerProfile_.objectiveData.is_object()) objectiveTracker_.fromJson(playerProfile_.objectiveData);
            if (!playerProfile_.equippedMainHand.empty() &&
                inventory_.hasItem(playerProfile_.equippedMainHand))
                playerWeaponId_ = playerProfile_.equippedMainHand;
                // Legacy saves (before 2026-09-15) carried coins as inventory ITEMS: move them
                // to the wallet so an old profile never shows a "gold_crown x30" block again.
                for (const char* coinId : {{"gold_crown", "gold_crowns", "gold", "gp", "coins"}}) {{
                    const int n = inventory_.countItem(coinId);
                    if (n > 0) {{ inventory_.removeItem(coinId, n); wallet_.addCoins(0, 0, 0, n, 0);
                                 LOG_INFO("{class_name}", "Profile migration: {{}} x{{}} -> wallet ({{}})", coinId, n, wallet_.toString()); }}
                }}
                if (playerProfile_.currencyData.is_object() && !playerProfile_.currencyData.empty()) {{
                    const auto& c = playerProfile_.currencyData;
                    wallet_ = Phyxel::Core::Currency{{}};
                    wallet_.addCoins(c.value("cp", 0), c.value("sp", 0), c.value("ep", 0), c.value("gp", 0), c.value("pp", 0));
                }}
            // Progression restore: XP round-trips directly; LEVEL is rebuilt by
            // re-running levelUp so class HP/hit-dice accrue properly (average
            // HP, deterministic — matches how the XP was originally earned).
            if (!playerSheet_.classes.empty() && playerProfile_.xp > 0) {{
                playerSheet_.experiencePoints = playerProfile_.xp;
                Phyxel::Core::DiceSystem dice;
                while (playerSheet_.totalLevel() < playerProfile_.level) {{
                    auto res = Phyxel::Core::CharacterProgression::levelUp(
                        playerSheet_, playerSheet_.classes[0].classId, dice, /*useAverageHP=*/true);
                    if (!res.success) break;
                }}
                LOG_INFO("{class_name}", "Progression restored: {{}} XP, level {{}}",
                         playerSheet_.experiencePoints, playerSheet_.totalLevel());
            }}
            return true;
        }}

        // G-116: a run starts with the authored intro card. `worldScene` is the scene the card
        // gates (a menu's New Game target); "" means there is no scene to load and the card
        // precedes GameScreen::startGame(). Shows once per run; without an authored card the
        // run starts at once.
        void {class_name}::beginRun(const std::string& worldScene) {{
            auto* sm = engine_ ? engine_->getSceneManager() : nullptr;
            const bool haveCard = introCard_.is_object() && !introCard_.empty();
            if (!haveCard || introShownThisRun_) {{
                if (!worldScene.empty()) {{ if (sm && sm->hasManifest()) sm->transitionTo(worldScene); }}
                else screen_.startGame();
                return;
            }}
            introShownThisRun_ = true;
            pendingRunScene_ = worldScene;
            pendingNarrativeOutcome_.clear();
            narrative_ = introCard_;
            // The menu scene's own panels would sit under the card and answer clicks: hide them.
            if (renderCoordinator_)
                if (auto* ui = renderCoordinator_->getUISystem())
                    for (const auto& [n, vis] : ui->getScreenList())
                        if (n.rfind("menu:", 0) == 0) ui->hideScreen(n);
            narrativeKeyHeld_ = true;   // the click / key that opened the card must not also close it
            screen_.setState(Phyxel::UI::ScreenState::Narrative);
            if (engine_) updateCursorMode(*engine_);
            LOG_INFO("{class_name}", "Narrative card shown: '{{}}' (gating '{{}}')", narrative_.value("title", ""), worldScene);
        }}

        void {class_name}::continueNarrative() {{
            if (screen_.getState() != Phyxel::UI::ScreenState::Narrative) return;
            const std::string next = pendingRunScene_;
            const std::string outcome = pendingNarrativeOutcome_;
            {{
                const std::string kind = narrative_.value("kind", std::string("narrative"));
                const nlohmann::json data = {{{{"id", narrative_.value("id", std::string())}},
                                             {{"title", narrative_.value("title", std::string())}},
                                             {{"kind", kind}}, {{"trigger", narrative_.value("trigger", std::string())}}}};
                triggers_.onEvent("narrative_closed", data);
                if (kind == "tutorial") triggers_.onEvent("tutorial_closed", data);
            }}
            pendingRunScene_.clear();
            pendingNarrativeOutcome_.clear();
            if (!outcome.empty()) {{
                LOG_INFO("{class_name}", "Narrative card acknowledged -> {{}}", outcome);
                if      (outcome == "victory")   screen_.showVictory();
                else if (outcome == "credits")   screen_.showCredits();
                else if (outcome == "main_menu") screen_.returnToMainMenu();
                else                              screen_.setState(Phyxel::UI::ScreenState::Playing);
                if (engine_) updateCursorMode(*engine_);
                return;
            }}
            LOG_INFO("{class_name}", "Narrative card acknowledged -> '{{}}'", next.empty() ? "start" : next);
            auto* sm = engine_ ? engine_->getSceneManager() : nullptr;
            if (!next.empty() && sm && sm->hasManifest()) {{
                // The transition's loading screen takes the state from here (Narrative -> Loading).
                if (!sm->transitionTo(next)) {{ LOG_WARN("{class_name}", "Narrative: could not transition to '{{}}'", next); screen_.returnToMainMenu(); }}
            }} else {{
                screen_.setState(Phyxel::UI::ScreenState::MainMenu);
                screen_.startGame();
            }}
            if (engine_) updateCursorMode(*engine_);
        }}

        void {class_name}::endSettleHold() {{
            loadingHold_ = -1.0f;
            // Every exit path restores the per-frame mesh budget: the settled branch, a new
            // transition that aborts a hold in flight, and shutdown. Left at the hold-time 40 ms
            // it would tax every gameplay frame for the rest of the session (auditor, 2026-09-24).
            if (renderCoordinator_) renderCoordinator_->setDirtyChunkBudgetMs(6.0);
        }}

        void {class_name}::onShutdown() {{
            LOG_INFO("{class_name}", "Shutting down...");
            cinematicTimeline_.clear();
            pathMotion_.clear();
            subtitles_.reset();
            video_.reset();
            semanticPoseHandles_.clear();
            semanticPosePreviousSuspension_.clear();
            // GPU debris first: the solver's buffers must go while the Vulkan device lives.
            debris().shutdown();
            endSettleHold();
            if (animWarmThread_.joinable()) animWarmThread_.join();   // never leave a parser running into static teardown
            // Release any cursor grab FIRST — quitting from Playing otherwise
            // tears the window down while it holds GLFW_CURSOR_DISABLED, which
            // can leave the OS cursor confined/hidden until the desktop refocuses.
            if (engine_ && engine_->getWindowManager())
                engine_->getWindowManager()->setCursorVisible(true);
            stopTestApi();  // stop the test API before tearing down subsystems it references
            // Automation runs against disposable package copies and has explicit
            // save endpoints for the one artifact it is allowed to retain (the
            // pre-baked world). Never turn a smoke/probe camera, inventory, or
            // temporary settings into a player's first-run state.
            const bool automation = engine_ && engine_->getConfig().testApiEnabled;
            if (!automation) {{
                savePlayerProfile();  // quit-save: profile -> active scene's world DB
                settings_.saveToFile("settings.json");
            }}
            // Owns Vulkan buffers and a raw VulkanDevice pointer. Destroy it
            // while that device is still alive; leaving it to the generated
            // game's destructor runs after EngineRuntime::shutdown and caused
            // a symbolized shutdown access violation (G-186).
            raycastVisualizer_.reset();
            rangedWeapons_.reset();
            playerHeldItem_.reset();
            npcHeldItems_.reset();   // before the renderer (its lights) and the kinematic manager (its meshes)
            itemEffects_.reset();
            doorManager_.reset();
            renderCoordinator_.reset();
            entities_.clear();
            playerCharacter_ = nullptr;
            aiConversationService_.reset();
            interactionManager_.reset();
            speechBubbleManager_.reset();
            dialogueSystem_.reset();
            storyEngine_.reset();
            npcManager_.reset();
            entityRegistry_.reset();
        }}
    """)


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Scaffold a new Phyxel game project."
    )
    parser.add_argument("name", help="Project/class name (e.g. MyAwesomeGame)")
    parser.add_argument(
        "--output", "-o",
        help="Output directory (default: Documents/PhyxelProjects/<name>)",
        default=None,
    )
    parser.add_argument(
        "--game-definition", "-g",
        help="Path to a game definition JSON file to generate from",
        default=None,
    )
    parser.add_argument(
        "--force", "-f",
        help="Regenerate the scaffold into an existing project directory "
             "(overwrites the generated C++/CMake files; back up local edits)",
        action="store_true",
    )
    args = parser.parse_args()

    phyxel_root = Path(__file__).resolve().parent.parent

    if args.output:
        output_dir = Path(args.output).resolve()
    else:
        docs = Path(os.environ.get("USERPROFILE", os.path.expanduser("~"))) / "Documents" / "PhyxelProjects" / args.name
        output_dir = docs

    if any((output_dir / f).exists() for f in ["CMakeLists.txt", "main.cpp"]) and not args.force:
        print(f"Error: {output_dir} already contains project files.", file=sys.stderr)
        print("Use --force to regenerate the scaffold in place (game.json/worlds/resources",
              file=sys.stderr)
        print("are only rewritten if --game-definition is passed; back up local C++ edits!).",
              file=sys.stderr)
        sys.exit(1)

    game_definition = None
    if args.game_definition:
        def_path = Path(args.game_definition).resolve()
        if not def_path.exists():
            print(f"Error: Game definition not found: {def_path}", file=sys.stderr)
            sys.exit(1)
        game_definition = json.loads(def_path.read_text(encoding="utf-8-sig"))

    create_project(args.name, output_dir, phyxel_root, game_definition)


if __name__ == "__main__":
    main()
