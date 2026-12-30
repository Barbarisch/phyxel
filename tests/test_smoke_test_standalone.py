"""Unit tests for the standalone runtime smoke-test contract."""

import sys
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import smoke_test_standalone as smoke  # noqa: E402


def test_probe_accepts_rendering_standalone():
    errors = smoke.evaluate_probe(
        {"standalone": True, "game": "ReferenceGame"},
        {"screen": "menu"},
        {"visible_chunk_count": 1, "total_visible_faces": 12},
    )
    assert errors == []


def test_probe_rejects_editor_or_empty_render():
    errors = smoke.evaluate_probe(
        {"standalone": False},
        {"screen": "unknown"},
        {"visible_chunk_count": 0, "total_visible_faces": 0},
    )
    assert "did not identify a standalone game" in errors[0]
    assert any("screen state" in error for error in errors)
    assert any("visible chunks" in error for error in errors)
    assert any("world faces" in error for error in errors)


def test_movement_requires_horizontal_locomotion():
    assert smoke.evaluate_movement((1.0, 10.0, 1.0), (1.0, 5.0, 1.0)) == [
        "injected forward input did not move the gameplay camera horizontally",
        "gameplay camera fell 5.00m during movement proof",
    ]


def test_movement_accepts_forward_motion_with_small_vertical_change():
    assert smoke.evaluate_movement((1.0, 10.0, 1.0), (1.0, 9.7, 2.0)) == []


def test_third_person_requires_moving_visible_player_and_trailing_camera():
    before = {
        "camera": {
            "mode": "third_person",
            "position": {"x": 0.0, "y": 2.0, "z": -4.0},
        },
        "entities": [
            {"id": "player", "position": {"x": 0.0, "y": 0.0, "z": 0.0}}
        ],
    }
    after = {
        "camera": {
            "mode": "third_person",
            "position": {"x": 1.0, "y": 2.0, "z": -4.0},
        },
        "entities": [
            {"id": "player", "position": {"x": 1.0, "y": 0.0, "z": 0.0}}
        ],
    }
    render = {
        "camera_owner_hidden": False,
        "camera_owner_alpha": 1.0,
        "characters_drawn_main": 1,
    }
    assert smoke.evaluate_third_person(before, after, render) == []


def test_third_person_rejects_missing_or_invisible_player():
    before = {
        "camera": {
            "mode": "third_person",
            "position": {"x": 0.0, "y": 2.0, "z": 0.0},
        },
        "entities": [],
    }
    after = {
        "camera": {
            "mode": "third_person",
            "position": {"x": 0.0, "y": 2.0, "z": 0.0},
        },
        "entities": [],
    }
    errors = smoke.evaluate_third_person(
        before,
        after,
        {
            "camera_owner_hidden": True,
            "camera_owner_alpha": 0.0,
            "characters_drawn_main": 0,
        },
    )
    assert any("does not expose the player" in error for error in errors)
    assert any("hidden" in error for error in errors)
    assert any("not fully visible" in error for error in errors)
    assert any("not drawn" in error for error in errors)


def test_third_person_rejects_static_player_and_collapsed_boom():
    before = {
        "camera": {
            "mode": "third_person",
            "position": {"x": 0.0, "y": 2.0, "z": 0.2},
        },
        "entities": [
            {"id": "player", "position": {"x": 0.0, "y": 0.0, "z": 0.0}}
        ],
    }
    after = {
        "camera": {
            "mode": "third_person",
            "position": {"x": 0.0, "y": 2.0, "z": 0.2},
        },
        "entities": [
            {"id": "player", "position": {"x": 0.0, "y": 0.0, "z": 0.0}}
        ],
    }
    errors = smoke.evaluate_third_person(
        before,
        after,
        {
            "camera_owner_hidden": False,
            "camera_owner_alpha": 1.0,
            "characters_drawn_main": 1,
        },
    )
    assert any("did not move" in error for error in errors)
    assert any("only 0.20m" in error for error in errors)


def test_non_third_person_camera_skips_avatar_contract():
    assert smoke.evaluate_third_person(
        {}, {"camera": {"mode": "first_person"}}, {}
    ) == []


def test_third_person_rejects_camera_that_does_not_follow_player():
    before = {
        "camera": {
            "mode": "third_person",
            "position": {"x": 0.0, "y": 2.0, "z": -4.0},
        },
        "entities": [
            {"id": "player", "position": {"x": 0.0, "y": 0.0, "z": 0.0}}
        ],
    }
    after = {
        "camera": {
            "mode": "third_person",
            "position": {"x": -1.0, "y": 2.0, "z": -4.0},
        },
        "entities": [
            {"id": "player", "position": {"x": 1.0, "y": 0.0, "z": 0.0}}
        ],
    }
    errors = smoke.evaluate_third_person(
        before,
        after,
        {
            "camera_owner_hidden": False,
            "camera_owner_alpha": 1.0,
            "characters_drawn_main": 1,
        },
    )
    assert any("moved away" in error for error in errors)


def test_shutdown_requires_accepted_request_clean_exit_and_no_force():
    assert smoke.evaluate_shutdown(True, {"success": True}, 0, False) == []
    errors = smoke.evaluate_shutdown(True, {"success": False}, 1, True)
    assert any("rejected" in error for error in errors)
    assert any("forced" in error for error in errors)
    assert any("code 1" in error for error in errors)


def test_a_menu_start_scene_passes_on_a_visible_menu_without_world_faces():
    """Feedback 2026-12-30 EndarSpire2: a multi-scene game starting on a menu scene draws no world - correct."""
    project = {"standalone": True, "game": "G"}
    render = {"visible_chunk_count": 0, "voxfound_clusters": 0, "total_visible_faces": 0, "voxfound_faces": 0}
    menu = {"screen": "intro", "scene_type": "menu", "scene_id": "main_menu", "visible_menus": ["menu:main"]}
    assert smoke.evaluate_probe(project, menu, render) == []
    blank = dict(menu, visible_menus=[])
    assert smoke.evaluate_probe(project, blank, render) == ["the start scene is a menu scene but no menu is visible"]
    world = {"screen": "playing", "scene_type": "world"}
    assert "no visible world faces were rendered" in smoke.evaluate_probe(project, world, render)
