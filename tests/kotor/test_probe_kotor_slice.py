import sys
from pathlib import Path

import pytest


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "kotor"))
import probe_kotor_slice


def test_door_crossing_uses_player_side_and_authored_rotation():
    door = {"position": {"x": 10.0, "y": 3.0, "z": 20.0}, "rotation": 90}
    crossing = probe_kotor_slice.door_crossing(door, (2.0, 18.5))
    assert crossing["midpoint"] == (10.0, 18.5)
    assert crossing["near"] == (8.5, 18.5)
    assert crossing["far"] == (11.5, 18.5)
    assert crossing["outward"] == pytest.approx((1.0, 0.0))


def test_door_crossing_flips_when_player_starts_on_other_side():
    door = {"position": {"x": 10.0, "y": 3.0, "z": 20.0}, "rotation": 0}
    crossing = probe_kotor_slice.door_crossing(door, (11.5, 25.0))
    assert crossing["midpoint"] == (11.5, 20.0)
    assert crossing["outward"] == (0.0, -1.0)
    assert crossing["near"] == (11.5, 21.5)
    assert crossing["far"] == (11.5, 18.5)


def test_entity_matching_accepts_generated_npc_prefix():
    state = {"entities": [
        {"id": "player", "position": {"x": 0, "z": 0}},
        {"id": "npc_Trask", "position": {"x": 1, "z": 2}},
    ]}
    assert probe_kotor_slice._entity(state, "Trask")["id"] == "npc_Trask"
    assert probe_kotor_slice._entity(state, "missing") is None


def test_complete_briefing_selects_direct_move_branch_and_observes_unlock(monkeypatch):
    calls = []
    locked = True

    def fake_request(_base, path, body=None, **_kwargs):
        nonlocal locked
        calls.append((path, body))
        if path == "/api/dialogue/start":
            return {"success": True}
        if path == "/api/dialogue/state":
            return {
                "active": True,
                "state": "choice_selection",
                "choices": [
                    {"index": 0, "target": "move"},
                    {"index": 1, "target": "explain"},
                ],
            }
        if path == "/api/dialogue/choice":
            assert body == {"index": 0}
            locked = False
            return {"success": True}
        if path == "/api/doors":
            return {"doors": [{"placed_object_id": "door_1", "locked": locked}]}
        return {"success": True}

    monkeypatch.setattr(probe_kotor_slice, "_request", fake_request)
    assert probe_kotor_slice._complete_briefing_unlock("unused", "Trask", "door_1")
    assert ("/api/dialogue/choice", {"index": 0}) in calls
