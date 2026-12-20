"""level_playability runtime validator (scripts/mcp/production_runtime.py), against a fake engine.

Feedback 2026-12-19 (EndarSpire2): a goal past a door that starts closed and an authored event opens read as
"NOT reachable (possible softlock)". With a closed door the cold graph cannot tell a story gate from a dead end:
the verdict is inconclusive (ok None - nothing recorded), naming the doors; with no closed door a blocked goal is
still a failure; a reachable goal passes at L3 via the NavGraph."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts" / "mcp"))
import production_runtime as pr  # noqa: E402


def _engine(monkeypatch, *, found, doors):
    calls = []

    def fake_get(base, path, timeout=8):
        calls.append(path)
        if path == "/api/state":
            return {"entities": [{"id": "player", "position": {"x": 10.2, "y": 30.9, "z": 20.4}}]}
        if path.startswith("/api/navgrid/cell"):
            return {"walkable": True}
        if path == "/api/triggers":
            return {"triggers": [{"id": "win", "when": {"event": "entity_reached_region", "entity": "player",
                                  "region": {"from": {"x": 40, "y": 30.875, "z": 68},
                                             "to": {"x": 48, "y": 33, "z": 72}}},
                                  "then": [{"type": "show_victory"}]}]}
        if path.startswith("/api/navgraph/path"):
            return {"found": found, "waypoints": [{"x": 1, "y": 2, "z": 3}] * (3 if found else 0)}
        if path == "/api/doors":
            return {"doors": doors, "count": len(doors)}
        return None

    monkeypatch.setattr(pr, "_get", fake_get)
    return calls


def test_reachable_goal_passes_via_the_navgraph(monkeypatch):
    calls = _engine(monkeypatch, found=True, doors=[])
    v = pr.rv_level_playability("http://localhost:8090")
    assert v["ok"] is True and v["reached"] == "L3", v
    assert "NavGraph" in v["evidence"]
    q = next(c for c in calls if c.startswith("/api/navgraph/path"))
    assert "y1=30.900" in q and "y2=30.875" in q and "x2=44.000" in q and "z2=70.000" in q, q


def test_goal_behind_a_closed_door_is_inconclusive_not_a_softlock(monkeypatch):
    _engine(monkeypatch, found=False, doors=[{"placed_object_id": "bridge_door", "is_open": False, "locked": True},
                                              {"placed_object_id": "open_door", "is_open": True, "locked": False}])
    v = pr.rv_level_playability("http://localhost:8090")
    assert v["ok"] is None and v.get("inconclusive") is True, v
    assert v["reached"] == "L3"
    assert "softlock" not in v["evidence"]
    assert "bridge_door (locked)" in v["evidence"] and "open_door" not in v["evidence"]
    assert v["closed_doors"] == [{"id": "bridge_door", "locked": True}]


def test_blocked_goal_with_no_closed_door_still_fails(monkeypatch):
    _engine(monkeypatch, found=False, doors=[])
    v = pr.rv_level_playability("http://localhost:8090")
    assert v["ok"] is False and v["reached"] == "L2", v
    assert "NOT reachable" in v["evidence"]
