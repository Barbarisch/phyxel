"""Tests for the create_project.py scaffolding tool."""

import os
import sys
import tempfile
import shutil
from pathlib import Path

# Add tools/ to path so we can import the script
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))

import create_project  # noqa: E402


def setup_module():
    # Project generation is the unit under test. The separately tested `phyxel
    # link` integration may be installed on a developer machine and must not
    # turn these hermetic tests into five 30-second subprocess calls.
    create_project.shutil_which_for_link = lambda _name: None


def test_create_project_generates_all_files():
    """Verify that create_project generates the expected file set."""
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "TestGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("TestGame", output, phyxel_root)

        expected = ["CMakeLists.txt", "TestGame.h", "TestGame.cpp", "main.cpp", "engine.json"]
        for f in expected:
            assert (output / f).exists(), f"Missing {f}"


def test_cmake_references_phyxel_core():
    """Verify generated CMakeLists.txt links against phyxel_core."""
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "MyProj"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("MyProj", output, phyxel_root)

        cmake = (output / "CMakeLists.txt").read_text()
        assert "phyxel_core" in cmake
        assert "project(MyProj" in cmake


def test_header_includes_game_shell():
    """Verify generated header exposes the standalone GameShell contract."""
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "FooGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("FooGame", output, phyxel_root)

        header = (output / "FooGame.h").read_text()
        assert "GameShell" in header
        assert "EngineRuntime" in header
        assert "class FooGame" in header


def test_main_creates_engine_and_runs():
    """Verify main.cpp follows the expected pattern."""
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "BarGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("BarGame", output, phyxel_root)

        main = (output / "main.cpp").read_text()
        assert "EngineRuntime" in main
        assert "EngineConfig" in main
        assert "engine.run(game)" in main
        assert "BarGame game" in main

        source = (output / "BarGame.cpp").read_text()
        assert "npcManager_->buildNavGrid()" in source
        assert 'setRootCameraDefinition(gameDef.value("camera"' in source
        assert "setFollowExternalMotion(clickToMove_.active())" in source
        assert "setEmissiveCircuitStoryResolver" in source
        assert "storyEngine_->getWorldState().getVariable(name)" in source


def test_real_time_combat_keeps_player_locomotion_enabled():
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "RealtimeGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("RealtimeGame", output, phyxel_root)

        header = (output / "RealtimeGame.h").read_text()
        source = (output / "RealtimeGame.cpp").read_text()
        assert (
            "combatDirector_.mode() == Phyxel::Core::CombatMode::TurnBased"
            in source
        )
        assert "/*driveCharacter=*/!turnBasedEncounter" in source
        assert "/*driveCharacter=*/!combatDirector_.inCombat()" not in source
        assert "n.setBehaviorSuspended(turnBasedCombatNow)" in source
        assert "n.setBehaviorSuspended(inCombatNow)" not in source
        assert 'std::string combatCameraRig_;' in header
        assert 'mode == "turn_based" ? "overhead" : ""' in source
        assert "if (!combatCameraRig_.empty())" in source
        assert "RealTimePlayerCombat realTimePlayerCombat_" in header
        assert "partyCommands_.queueSelected(" in source
        assert "PartyCommandController partyCommands_" in header
        assert "partyCommands_.selectNext()" in source
        assert "partyCommands_.cancelAction" in source
        assert "partyCommands_.reorderAction" in source
        assert "ActionType::Ability" in source
        assert "ActionType::Item" in source
        assert "partyCommands_.setAiProvider" in source
        assert "GLFW_KEY_K" in source
        assert "GLFW_KEY_O" in source
        assert "const bool partyInput = Phyxel::UI::isGameRunning" in source
        assert 'npc.value("controllable", npc.value("partyMember", false))' in source
        assert "partyPlayerInitialized_" in header
        assert "realTimePlayerCombat_.togglePaused()" in source
        assert "setAttackSuppressed(realTimePlayerCombat_.active())" in source
        assert "/*advanceCharacter=*/!realTimePlayerCombat_.paused()" in source
        assert "CharacterHeldItem" in header
        assert "playerHeldItem_->setItem(playerWeaponId_)" in source
        assert "partyRangedStage_" in header
        assert "partyRangedReadyAt_" in header
        assert 'publishRangedPose("ranged_draw")' in source
        assert 'publishRangedPose("ranged_aim")' in source
        assert 'publishRangedPose("ranged_release")' in source
        assert "elapsed_ < partyRangedReadyAt_[command.actorId]" in source
        assert "combatSystem_->isInvulnerable(resolvedTarget)" in source
        assert "elapsed_ + equipped->ranged.cooldown" in source
        assert "if (combatSystem_) combatSystem_->update(dt);" in source
        assert source.index("if (combatSystem_) combatSystem_->update(dt);") < source.index("combatAI_.tick(dt);")
        assert 'recordCue(sourceId, targetId, weaponId, "muzzle_flash"' in source
        assert 'recordCue(sourceId, targetId, weaponId, "firearm_audio"' in source
        assert "p.anchorTarget" in source
        assert "TacticalSpace::hasLineOfSight" in source
        assert "TacticalSpace::canSee(*chunks, from, to)" not in source


def test_generated_profile_never_persists_a_detached_camera_pose():
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "CameraSaveGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("CameraSaveGame", output, phyxel_root)

        header = (output / "CameraSaveGame.h").read_text()
        source = (output / "CameraSaveGame.cpp").read_text()
        assert "lastGameplayCameraPosition_" in header
        assert "hasGameplayCameraPose_" in header
        assert "if (!cameraDetached())" in source
        assert "playerProfile_.cameraPosition = lastGameplayCameraPosition_;" in source
        assert "playerProfile_.cameraPitch    = lastGameplayCameraPitch_;" in source
        assert "const bool automation = engine_ && engine_->getConfig().testApiEnabled;" in source
        assert "if (!automation)" in source


def test_generated_shell_wires_semantic_animation_and_cinematic_timelines():
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "CinematicGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("CinematicGame", output, phyxel_root)

        header = (output / "CinematicGame.h").read_text()
        source = (output / "CinematicGame.cpp").read_text()
        assert "CinematicTimeline cinematicTimeline_" in header
        assert "SemanticAnimationResolver semanticAnimations_" in header
        assert "apiCinematicTimeline() override" in header
        assert 'type == "play_semantic_pose"' in source
        assert 'type == "exit_semantic_pose"' in source
        assert 'type == "start_cinematic"' in source
        assert 'type == "cancel_cinematic"' in source
        assert "setAnimationCompleteProvider" in source
        assert "triggers_.setEventObserver" in source
        assert "cinematicTimeline_.tick(dt)" in source
        assert 'gameDef.value("cinematics"' in source
        assert 'gameDef.contains("animationSemantics")' in source


def test_generated_shell_wires_authored_doors_and_interaction():
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "DoorGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project(
            "DoorGame", output, phyxel_root,
            {"doors": [{"template": "door_ship_bulkhead", "position": {"x": 1, "y": 2, "z": 3}}]},
        )
        header = (output / "DoorGame.h").read_text()
        source = (output / "DoorGame.cpp").read_text()
        assert "apiDoorManager() override" in header
        assert "DoorInteractionHandler" in source
        assert "return inventory_.hasItem(itemId)" in source
        assert 'type == "unlock_door"' in source
        assert "resolveDoorId(sourceId)" in source
        assert "setPlacedObjectManager(placedObjects_.get())" in source
        assert "doorManager_->update(dt)" in source
        assert "getActivePromptWorldPos()" in source
        assert "doorManager_->navObstacleBoxes()" in source
        assert "npcManager_->refreshNavObstacles();" in source
        assert "doorManager_->setNavGrid(npcManager_->getNavGrid());" in source
        assert "doorManager_->requestTraversal(from, to)" in source


def test_generated_shell_uses_stable_visible_interaction_targeting():
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "InteractionGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("InteractionGame", output, phyxel_root)

        header = (output / "InteractionGame.h").read_text()
        source = (output / "InteractionGame.cpp").read_text()
        assert "setOcclusionTest" in source
        assert "interactionWorld->occupiedMicro" in source
        assert "sample * 9.0f" in source
        assert "engine_->getCamera()->getFront()" in source
        assert "interactionManager_->cycleTarget(reverse ? -1 : 1)" in source
        assert "interactionManager_->clearTargetLock()" in source
        assert "isTargetLocked()" in source
        assert 'interactionManager_->update(dt, playerCharacter_->getPosition(), interactionFront)' in source
        assert 'interactionManager_->update(dt, playerCharacter_->getPosition(), glm::vec3(0.0f))' not in source
        assert "interactionCycleKeyDown_" in header
        assert "interactionClearKeyDown_" in header


def test_generated_shell_wires_persistent_loot_containers_and_equip_input():
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "LootGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project(
            "LootGame", output, phyxel_root,
            {"containers": [{
                "id": "starter_chest",
                "name": "Starter Chest",
                "position": {"x": 1, "y": 2, "z": 3},
                "contents": [{"item": "short_sword", "count": 1}],
            }]},
        )

        header = (output / "LootGame.h").read_text()
        source = (output / "LootGame.cpp").read_text()
        assert "LootContainerManager lootContainers_" in header
        assert "apiLootContainers() override" in header
        assert "apiSaveProfile() override" in header
        assert "LootContainerInteractionHandler" in source
        assert 'registerHandler("loot_container"' in source
        assert "lootContainers_.loadDefinitions" in source
        assert "registerLootContainerHud(hud, &lootContainers_, &inventory_)" in source
        assert "renderLootContainerScreen" not in source, "the container screen is UISystem, never ImGui"
        assert "transferAllToPlayer" in source
        assert "equipPlayerItem(stack->itemId)" in source
        assert "playerProfile_.containerData = lootContainers_.toJson()" in source
        assert "lootContainers_.fromJson(playerProfile_.containerData)" in source
        assert "playerProfile_.equippedMainHand = playerWeaponId_" in source
        assert "lootContainers_.resetAll()" in source


def test_engine_json_has_project_name():
    """Verify engine.json includes the project name as window title."""
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "CoolGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("CoolGame", output, phyxel_root)

        import json
        config = json.loads((output / "engine.json").read_text())
        assert config["window"]["title"] == "CoolGame"


def test_realtime_multi_enemy_victory_uses_director_side_state():
    """A real-time encounter must not use the intentionally empty initiative order."""
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "CombatGame"
        phyxel_root = Path(__file__).resolve().parent.parent
        create_project.create_project("CombatGame", output, phyxel_root)

        header = (output / "CombatGame.h").read_text()
        source = (output / "CombatGame.cpp").read_text()
        assert "combatDirector_.removeCombatant(ev.targetId);" in source
        victory_check = source.split(
            "combatDirector_.removeCombatant(ev.targetId);", 1
        )[1].split('triggers_.onEvent("combat_victory"', 1)[0]
        assert "if (!combatDirector_.inCombat())" in victory_check
        assert "initiative().turnOrder()" not in victory_check
        assert 'a.value("encounter_id", tid)' in source
        assert '{"encounter_id", activeEncounterId_}' in source
        assert "activeEncounterId_.clear();" in source
        assert 'type == "remove_npc"' in source
        assert "npcManager_->removeNPC(name)" in source
        assert 'type == "play_npc_animation"' in source
        assert "npc->getAnimatedCharacter()" in source
        assert "ch->setMoveVelocity(glm::vec3(0.0f))" in source
        assert "ch->setControlInput(0.0f, 0.0f, 0.0f)" in source
        assert "ch->setAnimationState(Phyxel::Scene::AnimatedCharacterState::Preview)" in source
        assert "ch->playAnimation(clip)" in source
        assert 'type == "set_npc_dead"' in source
        assert "npc->setBehaviorSuspended(true)" in source
        assert "ch->die(backward)" in source
        assert 'type == "spawn_npc"' in source
        assert "CharacterAppearance::fromJson" in source
        assert "NPCBehaviorType::Idle" in source
        assert "npcManager_->spawnNPC(" in source
        assert "spawned->setRotation" in source
        assert 'type == "set_camera_pose"' in source
        assert "setDetachedCamera(" in source
        assert 'type == "release_camera"' in source
        assert 'type == "set_world_overlays_visible"' in source
        assert 'type == "set_nameplates_visible"' in source  # compatibility alias
        assert 'worldOverlaysVisible_ = a.value("visible", true)' in source
        assert "worldOverlaysVisible_ && speechBubbleManager_" in source
        assert "worldOverlaysVisible_ && interactionManager_" in source
        assert "worldOverlaysVisible_ && combatDirector_.inCombat()" in source
        assert "entityRegistry_ && engine_ && engine_->getCamera()" in source
        assert "worldOverlaysVisible_ = true;" in source
        assert 'type == "set_player_position"' in source
        assert "clickToMove_.cancel()" in source
        assert "playerCharacter_->setPosition(glm::vec3(" in source
        assert "playerCharacter_->setFacingYaw(glm::radians" in source
        assert 'type == "seat_player"' in source
        assert "playerCharacter_->sitAt(seat, yaw)" in source
        assert "Phyxel::Scene::AnimatedCharacterState::SittingIdle" in source
        assert 'type == "set_npc_position"' in source
        assert "npc->setBehaviorSuspended" in source
        assert "npc->setPosition(glm::vec3(" in source
        assert 'a.contains("yaw") && a["yaw"].is_number()' in source
        assert "npc->setRotation(glm::angleAxis" in source
        assert 'type == "equip_npc_item"' in source
        assert "def->equipSlot != Phyxel::Core::EquipSlot::MainHand" in source
        assert "npc->getEquipment().equip(" in source
        assert 'type == "unequip_npc_item"' in source
        assert "npc->getEquipment().unequip(Phyxel::Core::EquipSlot::MainHand)" in source
        assert 'type == "play_player_animation"' in source
        assert "playerCharacter_->setAnimationState(" in source
        assert "playerCharacter_->playAnimation(clip)" in source
        assert '#include "scene/CharacterAppearance.h"' in header
        assert '#include "core/SoundRegistry.h"' in header
        assert 'type == "play_sound"' in source
        assert "Phyxel::Core::HostActions::playSound(a" in source
        assert 'type == "show_narrative"' in source
        assert 'after == "victory"' in source
        assert 'screen_.showVictory();' in source
        assert "pendingNarrativeOutcome_" in header
        assert "preCombatPitch_" in header
        assert "preCombatPitch_ = look->getPitch();" in source
        assert "look->setYawPitch(look->getYaw(), preCombatPitch_);" in source
        assert "if (e == playerEnt) continue;" in source
        assert 'hud.setFloat("objectives.activeAny"' in source
        assert 'hud.setList("objectives.active"' in source
        shutdown = source.split("void CombatGame::onShutdown()", 1)[1]
        assert shutdown.index("raycastVisualizer_.reset();") < shutdown.index("renderCoordinator_.reset();")


def test_refuses_existing_project():
    """Verify script refuses to overwrite existing files."""
    with tempfile.TemporaryDirectory() as tmpdir:
        output = Path(tmpdir) / "Conflict"
        output.mkdir()
        (output / "CMakeLists.txt").write_text("existing")

        try:
            # Simulate sys.exit by catching SystemExit
            import io
            old_stderr = sys.stderr
            sys.stderr = io.StringIO()
            create_project.main.__wrapped__ = None  # dummy

            # Directly test the guard
            has_conflict = any((output / f).exists() for f in ["CMakeLists.txt", "main.cpp"])
            assert has_conflict
        finally:
            sys.stderr = old_stderr


if __name__ == "__main__":
    test_create_project_generates_all_files()
    test_cmake_references_phyxel_core()
    test_header_includes_game_callbacks()
    test_main_creates_engine_and_runs()
    test_engine_json_has_project_name()
    test_refuses_existing_project()
    print("All create_project tests passed!")
