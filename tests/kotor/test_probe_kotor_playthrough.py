import math
import inspect
import sys
import pytest
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "kotor"))
import probe_kotor_playthrough


def test_packaged_encounter_gate_uses_player_input_not_test_damage():
    source = inspect.getsource(probe_kotor_playthrough._fight_encounter)
    assert '_inject_key(base, "F")' in source
    assert "/api/rpg/entity_damage" not in source
    assert "/api/rpg/entity_health" in source


def test_horizontal_separation_ignores_height_for_confrontation_staging():
    assert probe_kotor_playthrough.MIN_CONFRONTATION_ACTOR_SEPARATION_METRES == 0.65
    separation = probe_kotor_playthrough.horizontal_separation(
        (43.0, 31.9, 118.0), (43.3, 50.0, 118.6),
    )
    assert separation == pytest.approx(math.hypot(0.3, 0.6))
    assert separation >= probe_kotor_playthrough.MIN_CONFRONTATION_ACTOR_SEPARATION_METRES


def test_terminal_death_pose_requires_death_state_and_completed_one_shot():
    held = probe_kotor_playthrough.terminal_death_pose({
        "state": "Death",
        "clip": "death_back",
        "anim_time": 2.24,
        "duration": 2.25,
        # The engine's legacy normalized progress wraps at exact duration;
        # terminal evidence deliberately uses absolute time instead.
        "progress": 0.0,
    })
    assert held == {
        "state": "Death",
        "clip": "death_back",
        "anim_time": 2.24,
        "duration": 2.25,
        "completion": pytest.approx(2.24 / 2.25),
    }
    assert probe_kotor_playthrough.terminal_death_pose({
        "state": "Preview", "clip": "death_back",
        "anim_time": 2.25, "duration": 2.25,
    }) is None
    assert probe_kotor_playthrough.terminal_death_pose({
        "state": "Death", "clip": "death_back",
        "anim_time": 1.0, "duration": 2.25,
    }) is None


def test_authored_preview_pose_requires_the_recovered_guard_clip():
    assert probe_kotor_playthrough.authored_preview_pose({
        "state": "Preview", "clip": "standing",
        "anim_time": 0.45, "duration": 1.0,
    }, "standing") == {
        "state": "Preview", "clip": "standing",
        "anim_time": 0.45, "duration": 1.0,
    }
    assert probe_kotor_playthrough.authored_preview_pose({
        "state": "Preview", "clip": "sword1h_light1",
    }, "standing") is None
    assert probe_kotor_playthrough.authored_preview_pose({
        "state": "Death", "clip": "standing",
    }, "standing") is None
    upright = probe_kotor_playthrough.authored_preview_pose({
        "state": "Preview", "clip": "idle",
        "bone_bounds": [
            {"min": [0.0, 32.0, 0.0], "max": [0.1, 32.3, 0.1]},
            {"min": [0.0, 33.5, 0.0], "max": [0.1, 33.8, 0.1]},
        ],
    }, "idle", minimum_height=1.5)
    assert upright is not None
    assert upright["measured_height"] == pytest.approx(1.8)
    assert probe_kotor_playthrough.authored_preview_pose({
        "state": "Preview", "clip": "idle",
        "bone_bounds": [
            {"min": [0.0, 32.0, 0.0], "max": [0.1, 33.2, 0.1]},
        ],
    }, "idle", minimum_height=1.5) is None


def test_distinctive_player_identity_requires_rear_marker_and_palette_distance():
    player_appearance = {
        "torsoColor": {"r": 0.30, "g": 0.135, "b": 0.055, "a": 1.0},
        "attachments": [{
            "label": "player_back_identifier",
            "bone": "Spine2",
            "parts": [
                {
                    "offset": [0.0, 0.1, -0.13],
                    "color": {"r": 0.08, "g": 0.46, "b": 0.62, "a": 1.0},
                },
                {
                    "offset": [0.0, 0.0, -0.13],
                    "color": [0.88, 0.64, 0.20, 1.0],
                },
            ],
        }],
    }
    companion_appearance = {
        "torsoColor": {"r": 0.13, "g": 0.22, "b": 0.27, "a": 1.0},
    }
    definition = {
        "player": {"appearance": player_appearance},
        "npcs": [{"name": "Trask", "appearance": companion_appearance}],
    }

    identity = probe_kotor_playthrough.distinctive_player_identity(
        definition, "Trask",
    )
    assert identity is not None
    assert identity["attachment"] == "player_back_identifier"
    assert identity["palette_distance"] > 0.20
    assert identity["back_contrast"] > 0.30
    assert identity["rear_facing_parts"] == 2

    player_appearance["torsoColor"] = companion_appearance["torsoColor"]
    assert probe_kotor_playthrough.distinctive_player_identity(
        definition, "Trask",
    ) is None
    player_appearance["torsoColor"] = {
        "r": 0.30, "g": 0.135, "b": 0.055, "a": 1.0,
    }
    player_appearance["attachments"] = []
    assert probe_kotor_playthrough.distinctive_player_identity(
        definition, "Trask",
    ) is None


def _definition():
    return {
        "triggers": [
            {
                "id": "fight",
                "when": {
                    "event": "entity_reached_region",
                    "region": {
                        "from": {"x": 2, "y": 4, "z": 6},
                        "to": {"x": 4, "y": 8, "z": 10},
                    },
                },
                "then": [{
                    "type": "start_combat",
                    "participants": [
                        {"entity_id": "player", "player_side": True},
                        {"entity_id": "npc_one"},
                        {"entity_id": "npc_two", "initiative_bonus": 2},
                    ],
                }],
            }
        ]
    }


def test_trigger_region_and_encounter_are_definition_driven():
    fight = probe_kotor_playthrough.trigger(_definition(), "fight")
    assert probe_kotor_playthrough.region_center(fight) == (3.0, 6.0, 8.0)
    assert probe_kotor_playthrough.encounter_participants(fight) == [
        "npc_one", "npc_two"
    ]
    assert probe_kotor_playthrough.trigger_action(fight, "start_combat") == (
        fight["then"][0]
    )


def test_objective_map_indexes_stable_ids_and_ignores_malformed_items():
    response = {
        "objectives": [
            {"id": "first", "status": "completed"},
            {"title": "missing id"},
            {"id": "second", "hidden": True},
        ]
    }
    assert probe_kotor_playthrough.objective_map(response) == {
        "first": {"id": "first", "status": "completed"},
        "second": {"id": "second", "hidden": True},
    }


def test_held_item_map_indexes_live_drawn_items_and_ignores_malformed_entries():
    response = {
        "list": [
            {"name": "Trask", "held": "energy_blade_blue", "lights": [{"id": 7}]},
            {"held": "missing name"},
            "not an object",
            {"name": "Darth Bandon", "held": "energy_blade_red", "lights": [{"id": 9}]},
        ]
    }
    assert probe_kotor_playthrough.held_item_map(response) == {
        "Trask": response["list"][0],
        "Darth Bandon": response["list"][3],
    }


def test_ranged_shot_evidence_requires_lit_visual_launch_and_real_damage(monkeypatch):
    launch = {
        "sequence": 8,
        "type": "launched",
        "shot_id": "shot_3",
        "source_id": "npc_Boarder Alpha",
        "target_id": "player",
        "weapon_id": "energy_pistol",
        "position": [10.0, 2.0, 20.0],
        "light": True,
        "light_radius": 3.8,
        "light_intensity": 2.3,
        "visual_id": "proj_12",
        "visual_tracks_target": True,
    }
    cues = [
        {
            "sequence": sequence,
            "type": "cue",
            "source_id": "npc_Boarder Alpha",
            "cue": cue,
        }
        for sequence, cue in enumerate((
            "ranged_draw", "ranged_aim", "ranged_release",
            "muzzle_flash", "firearm_audio",
        ), start=2)
    ]
    responses = iter([
        {
            "success": True,
            "visual_active_projectiles": 1,
            "active": [{
                "id": "shot_3",
                "source_id": "npc_Boarder Alpha",
                "target_id": "player",
                "weapon_id": "energy_pistol",
                "light": True,
            }],
            "events": [*cues, launch],
            "totals": {"launched": 1, "impacts": 0, "damage": 0.0},
        },
        {
            "success": True,
            "visual_active_projectiles": 0,
            "active": [],
            "events": [*cues, launch, {
                "sequence": 9,
                "type": "impact",
                "shot_id": "shot_3",
                "source_id": "npc_Boarder Alpha",
                "target_id": "player",
                "weapon_id": "energy_pistol",
                "position": [12.0, 2.0, 20.0],
                "damage": {"actualDamage": 6.0, "killed": False},
            }],
            "totals": {"launched": 1, "impacts": 1, "damage": 6.0},
        },
    ])

    monkeypatch.setattr(
        probe_kotor_playthrough, "_request",
        lambda _base, path, payload: (
            next(responses)
            if path == "/api/rpg/ranged_weapons" and payload["since"] == 7
            else pytest.fail((path, payload))
        ),
    )
    monkeypatch.setattr(probe_kotor_playthrough.time, "sleep", lambda _: None)

    evidence = probe_kotor_playthrough._wait_for_ranged_shot(
        "http://test", ["npc_Boarder Alpha", "npc_Boarder Beta"], since=7,
    )

    assert evidence["shot_id"] == "shot_3"
    assert evidence["weapon_id"] == "energy_pistol"
    assert evidence["target_id"] == "player"
    assert evidence["actual_damage"] == 6.0
    assert evidence["light_radius"] == 3.8
    assert evidence["visual_id"] == "proj_12"
    assert evidence["visual_tracks_target"] is True
    assert evidence["cues"] == [
        "firearm_audio", "muzzle_flash", "ranged_aim",
        "ranged_draw", "ranged_release",
    ]
    assert evidence["visual_sample"]["id"] == "shot_3"


def test_strike_sync_requires_fall_to_begin_near_declared_hit_phase():
    attacker = {
        "clip": "sword1h_light1",
        "progress": 0.08,
        "anim_time": 0.075,
        "duration": 0.94,
    }
    victim = {"clip": "death_back", "progress": 0.03}

    assert probe_kotor_playthrough.strike_sync_snapshot(attacker, victim) == {
        "attack_progress": 0.08,
        "death_progress": 0.03,
        "attack_anim_time": 0.075,
        "attack_duration": 0.94,
    }

    # The previous coarse blade and stale clip metadata claimed much later phases.
    assert probe_kotor_playthrough.strike_sync_snapshot(
        {**attacker, "progress": 0.61}, victim,
    ) is None
    assert probe_kotor_playthrough.strike_sync_snapshot(
        {**attacker, "progress": 0.33}, victim,
    ) is None
    assert probe_kotor_playthrough.strike_sync_snapshot(
        attacker, {**victim, "progress": 0.35},
    ) is None
    assert probe_kotor_playthrough.strike_sync_snapshot(
        {**attacker, "clip": "idle"}, victim,
    ) is None


def test_held_item_contact_uses_live_bounds_against_actor_capsule():
    item = {
        "held_bounds": {
            "min": [9.6, 32.8, 19.9],
            "max": [10.2, 33.4, 20.1],
        },
    }
    actor = {"x": 10.5, "y": 32.0, "z": 20.0}

    contact = probe_kotor_playthrough.held_item_actor_contact(item, actor)
    assert contact is not None
    assert contact["horizontal_clearance"] == pytest.approx(0.3)
    assert contact["vertical_overlap"] == pytest.approx(0.6)

    assert probe_kotor_playthrough.held_item_actor_contact(
        {"held_bounds": {"min": [8.0, 32.8, 19.9], "max": [9.0, 33.4, 20.1]}},
        actor,
    ) is None
    assert probe_kotor_playthrough.held_item_actor_contact({}, actor) is None


def test_held_item_bone_contact_requires_visible_aabb_overlap():
    item = {"held_bounds": {"min": [1.0, 2.0, 3.0], "max": [2.0, 3.0, 4.0]}}
    animation = {"bone_bounds": [
        {"name": "Chest", "min": [1.5, 2.5, 3.5], "max": [2.5, 3.5, 4.5]},
    ]}

    contact = probe_kotor_playthrough.held_item_bone_contact(item, animation)
    assert contact is not None
    assert contact["bone"] == "Chest"
    assert contact["overlap"] == pytest.approx([0.5, 0.5, 0.5])
    assert probe_kotor_playthrough.held_item_bone_contact(
        item,
        {"bone_bounds": [
            {"name": "Chest", "min": [2.1, 2.5, 3.5], "max": [2.5, 3.5, 4.5]},
        ]},
    ) is None


def test_interaction_key_tracks_the_authored_control_scheme():
    assert probe_kotor_playthrough.interaction_key({
        "camera": {"controlScheme": "wow"}
    }) == "F"
    assert probe_kotor_playthrough.interaction_key({
        "camera": {"controlScheme": "fps"}
    }) == "E"
    assert probe_kotor_playthrough.interaction_key({}) == "E"


def test_camera_distance_measures_horizontal_trailing_boom_not_eye_height():
    state = {
        "entities": [{
            "id": "player",
            "position": {"x": 1.0, "y": 2.0, "z": 3.0},
        }],
        "camera": {
            "position": {"x": 4.0, "y": 6.0, "z": 3.0},
            "yaw": 90.0,
        },
    }
    assert probe_kotor_playthrough.camera_distance_from_player(state) == pytest.approx(3.0)
    assert probe_kotor_playthrough.camera_shoulder_offset_from_player(state) == pytest.approx(-3.0)

    state["camera"]["position"] = {"x": 0.55, "y": 6.0, "z": -1.0}
    assert probe_kotor_playthrough.camera_shoulder_offset_from_player(state) == pytest.approx(0.45)


def test_companion_formation_measures_visible_lateral_and_depth_separation():
    state = {
        "entities": [
            {"id": "player", "position": {"x": 10.0, "y": 2.0, "z": 20.0}},
            {"id": "npc_Trask", "name": "Trask",
             "position": {"x": 8.75, "y": 2.0, "z": 17.5}},
        ],
        "camera": {"yaw": 90.0},
    }

    formation = probe_kotor_playthrough.companion_formation_from_camera(
        state, "Trask",
    )
    assert formation is not None
    assert formation["horizontal_separation"] == pytest.approx(math.hypot(1.25, 2.5))
    assert formation["camera_right_separation"] == pytest.approx(1.25)
    assert formation["camera_depth_separation"] == pytest.approx(-2.5)
    assert probe_kotor_playthrough.companion_formation_from_camera(
        state, "missing",
    ) is None


def test_camera_fov_reads_the_live_runtime_projection_value():
    assert probe_kotor_playthrough.camera_fov({
        "camera": {"fov": 55.0}
    }) == 55.0
    assert probe_kotor_playthrough.camera_fov({}) == 0.0


def test_player_weapon_pose_requires_a_stable_rendered_bone_attachment():
    item = {"pose": {
        "valid": True,
        "samples": 42,
        "grip_error": 0.00004,
        "axis_delta_degrees": 0.25,
        "bone_grip": [10.0, 4.0, -2.0],
        "item_grip": [10.00004, 4.0, -2.0],
        "long_axis": [0.0, 1.0, 0.0],
    }}

    assert probe_kotor_playthrough.player_weapon_pose(item) == {
        **item["pose"],
        "long_axis_length": 1.0,
    }


@pytest.mark.parametrize("pose", [
    {},
    {"valid": False, "samples": 1, "grip_error": 0.0,
     "axis_delta_degrees": 0.0, "bone_grip": [0, 0, 0],
     "item_grip": [0, 0, 0], "long_axis": [0, 1, 0]},
    {"valid": True, "samples": 1, "grip_error": 0.01,
     "axis_delta_degrees": 0.0, "bone_grip": [0, 0, 0],
     "item_grip": [0, 0, 0], "long_axis": [0, 1, 0]},
    {"valid": True, "samples": 1, "grip_error": 0.0,
     "axis_delta_degrees": 0.0, "bone_grip": [0, 0, 0],
     "item_grip": [0, 0, 0], "long_axis": [0, 2, 0]},
])
def test_player_weapon_pose_rejects_missing_drifted_or_unscaled_evidence(pose):
    with pytest.raises(RuntimeError):
        probe_kotor_playthrough.player_weapon_pose({"pose": pose})


def test_lighting_summary_keeps_emitter_budget_and_cost_evidence():
    assert probe_kotor_playthrough.lighting_summary({
        "registered_point": 508,
        "uploaded_point": 32,
        "dropped_point": 476,
        "max_point": 32,
        "point_transitions_active": 4,
        "point_selection_churn": 7,
        "minimum_uploaded_point_gain": 0.625,
        "by_source": {"emissive_voxel": 508},
        "cpu_ms": {
            "emitter_hash": 0.0047,
            "emitter_rebuild_last": 0.567,
            "select_sort": 0.0177,
        },
    }) == {
        "registered_point": 508,
        "uploaded_point": 32,
        "dropped_point": 476,
        "max_point": 32,
        "point_transitions_active": 4,
        "point_selection_churn": 7,
        "minimum_uploaded_point_gain": 0.625,
        "emissive_voxel": 508,
        "emitter_hash_ms": 0.0047,
        "emitter_rebuild_ms": 0.567,
        "select_sort_ms": 0.0177,
    }


def test_command_briefing_selects_orders_and_requires_objective_action(monkeypatch):
    calls = []
    objective_checks = iter([
        {"id": "receive_escape_orders", "status": "active"},
        {"id": "receive_escape_orders", "status": "completed"},
    ])

    def fake_objective(_base, objective_id):
        assert objective_id == "receive_escape_orders"
        return next(objective_checks)

    def fake_request(_base, path, payload=None, **_kwargs):
        calls.append((path, payload))
        if path == "/api/dialogue/start":
            return {"success": True}
        if path == "/api/dialogue/state":
            return {
                "active": True,
                "state": "choice_selection",
                "choices": [
                    {"index": 0, "target": "orders"},
                    {"index": 1, "target": "situation"},
                ],
            }
        if path == "/api/dialogue/choice":
            return {"success": True}
        if path == "/api/dialogue/end":
            return {"success": True}
        raise AssertionError(path)

    monkeypatch.setattr(probe_kotor_playthrough, "_objective", fake_objective)
    monkeypatch.setattr(probe_kotor_playthrough, "_request", fake_request)
    monkeypatch.setattr(probe_kotor_playthrough.time, "sleep", lambda _seconds: None)

    result = probe_kotor_playthrough._complete_command_briefing("http://test")

    assert result == {
        "survivor": "Carth",
        "branch": "orders",
        "completed": True,
        "screenshot": None,
    }
    assert ("/api/dialogue/start", {"npc": "Carth"}) in calls
    assert ("/api/dialogue/choice", {"index": 0}) in calls
    assert calls[-1][0] == "/api/dialogue/end"


def test_pod_screenshot_pose_frames_console_from_interaction_side():
    definition = {
        "structures": [{
            "template": "ship_escape_console",
            "position": {"x": 10.0, "y": 2.0, "z": 20.0},
            "rotation": 0,
        }],
    }
    pod_trigger = {
        "when": {
            "region": {
                "from": {"x": 10.75, "y": 2.0, "z": 21.5},
                "to": {"x": 11.75, "y": 3.0, "z": 22.5},
            },
        },
    }

    pose = probe_kotor_playthrough.pod_screenshot_pose(definition, pod_trigger)

    assert pose["detach"] is True
    assert pose["projection"] == "perspective"
    assert pose["fov"] == 45.0
    assert pose["x"] == 12.45
    assert pose["y"] == 3.525
    assert pose["z"] == 23.4
    assert -115.0 < pose["yaw"] < -105.0
    assert -15.0 < pose["pitch"] < -5.0


def test_encounter_screenshot_pose_frames_authored_approach():
    definition = {
        "player": {"position": {"x": 0.0, "y": 1.0, "z": 0.0}},
    }
    encounter = {
        "when": {"region": {
            "from": {"x": 0.0, "y": 30.0, "z": 8.0},
            "to": {"x": 2.0, "y": 34.0, "z": 10.0},
        }},
    }

    pose = probe_kotor_playthrough.encounter_screenshot_pose(
        definition, encounter,
    )

    assert pose["detach"] is True
    assert pose["projection"] == "perspective"
    assert pose["fov"] == 45.0
    assert pose["y"] == pytest.approx(33.0)
    assert pose["pitch"] < 0.0
    # Camera sits behind the encounter center relative to the authored approach.
    assert pose["x"] * 1.0 + pose["z"] * 9.0 < 9.0 * 9.0


def test_player_detail_pose_uses_live_facing_and_frames_from_front():
    state = {
        "entities": [{
            "id": "player",
            "position": {"x": 10.0, "y": 32.0, "z": 20.0},
            "yaw": 0.0,
        }],
        "player": {"yaw": math.pi / 2.0},
    }
    definition = {"camera": {"fov": 55.0}}

    pose = probe_kotor_playthrough.player_detail_screenshot_pose(
        state, definition,
    )

    assert pose["detach"] is True
    assert pose["projection"] == "perspective"
    assert pose["fov"] == 40.0
    # At +90 degrees the character faces +X; camera sits in front and slightly
    # to character-right, then looks back toward the upper body.
    assert pose["x"] == pytest.approx(12.35)
    assert pose["z"] == pytest.approx(19.45)
    assert abs(pose["yaw"]) > 150.0
    assert pose["pitch"] < 0.0


def test_command_station_screenshot_pose_frames_right_station_three_quarter():
    definition = {
        "camera": {"fov": 55.0},
        "structures": [
            {
                "template": "ship_command_station",
                "position": {"x": 20.0, "y": 32.0, "z": 40.0},
                "rotation": 0,
            },
            {
                "template": "ship_command_station",
                "position": {"x": 34.0, "y": 32.0, "z": 40.0},
                "rotation": 0,
            },
        ],
    }

    pose = probe_kotor_playthrough.command_station_screenshot_pose(definition)

    assert pose["detach"] is True
    assert pose["projection"] == "perspective"
    assert pose["fov"] == 50.0
    assert pose["x"] == pytest.approx(30.875)
    assert pose["y"] == pytest.approx(33.55)
    assert pose["z"] == pytest.approx(46.5)
    assert pose["yaw"] == pytest.approx(-64.3, abs=0.1)
    assert pose["pitch"] < 0.0


def test_command_station_gameplay_target_faces_right_station_with_actor_clearance():
    definition = {
        "structures": [
            {
                "template": "ship_command_station",
                "position": {"x": 20.0, "y": 32.0, "z": 40.0},
                "rotation": 0,
            },
            {
                "template": "ship_command_station",
                "position": {"x": 34.0, "y": 32.0, "z": 40.0},
                "rotation": 0,
            },
        ],
    }

    assert probe_kotor_playthrough.command_station_gameplay_target(definition) == (
        29.5, 33.0, 41.5,
    )


def test_command_station_gameplay_target_respects_asset_rotation():
    definition = {
        "structures": [
            {
                "template": "ship_command_station",
                "position": {"x": 10.0, "y": 5.0, "z": 20.0},
                "rotation": 90,
            },
        ],
    }

    target = probe_kotor_playthrough.command_station_gameplay_target(definition)
    assert target == pytest.approx((11.5, 6.0, 24.5))


def test_command_briefing_target_stops_short_along_story_route():
    definition = {
        "npcs": [{
            "name": "Carth",
            "position": {"x": 10.0, "y": 32.25, "z": 20.0},
        }],
    }
    previous = {
        "when": {"region": {
            "from": {"x": 7.0, "y": 30.0, "z": 10.0},
            "to": {"x": 9.0, "y": 34.0, "z": 12.0},
        }},
    }

    target = probe_kotor_playthrough.command_briefing_target(
        definition, previous,
    )

    assert target[1] == 32.25
    assert math.hypot(target[0] - 10.0, target[2] - 20.0) == pytest.approx(2.2)
    assert target[0] < 10.0
    assert target[2] < 20.0


def test_wrapped_yaw_delta_uses_the_short_arc():
    assert probe_kotor_playthrough.wrapped_yaw_delta(-90.0, -12.8) == pytest.approx(-77.2)
    assert probe_kotor_playthrough.wrapped_yaw_delta(-179.0, 179.0) == pytest.approx(2.0)
    assert probe_kotor_playthrough.wrapped_yaw_delta(179.0, -179.0) == pytest.approx(-2.0)
