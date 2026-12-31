"""The acceptance runner (feedback EndarSpire2 2026-12-31) against a fake engine: only player routes are allowed,
waits and ordered event checks have deadlines, and one artifact records everything.

Run: python -m pytest tests/test_acceptance_runner.py -q
"""
from __future__ import annotations

import asyncio
import json
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts" / "mcp"))
import acceptance_runner as ar  # noqa: E402


class FakeEngine:
    """Clicking 'talk' starts a dialogue; input key 1 picks a choice and ends it."""

    def __init__(self):
        self.state = "idle"
        self.events = []
        self.posts = []

    def _emit(self, t):
        self.events.append({"id": len(self.events) + 1, "type": t})

    async def get(self, path, params):
        if path == "/api/status":
            return {"status": "ok", "load": {"active": False}, "game_loop": {"responsive": True}}
        if path == "/api/events":
            since = int((params or {}).get("since", 0))
            evs = [e for e in self.events if e["id"] > since]
            return {"events": evs, "cursor": self.events[-1]["id"] if self.events else since}
        if path == "/api/dialogue/state":
            return {"state": self.state, "choices": [{"text": "a"}, {"text": "b"}] if self.state == "choice" else []}
        if path == "/api/screenshot":
            return {"success": False, "error": "no window"}
        return {"error": "unknown"}

    async def post(self, path, body):
        self.posts.append((path, body))
        if path == "/api/ui/click" and body.get("id") == "talk":
            self.state = "choice"
            self._emit("dialogue_started")
            return {"success": True, "consumed": True}
        if path == "/api/ui/click":
            return {"success": True, "consumed": False}
        if path == "/api/input/inject" and body.get("keys") == ["1"] and self.state == "choice":
            self.state = "idle"
            self._emit("dialogue_choice")
            self._emit("dialogue_ended")
            return {"success": True}
        return {"success": True}


def run(scenario, tmp_path, eng=None):
    eng = eng or FakeEngine()
    restarted = []

    async def restart():
        restarted.append(True)
        return {"success": True}

    res = asyncio.run(ar.Runner(eng.get, eng.post, restart, tmp_path / "out").run(scenario))
    return res, eng, restarted


def test_a_player_route_passes_and_writes_one_artifact(tmp_path):
    res, eng, restarted = run({"name": "talk", "steps": [
        {"click": {"screen": "hud", "id": "talk"}},
        {"wait": {"get": "/api/dialogue/state", "path": "state", "equals": "choice", "timeout": 2}},
        {"assert": {"get": "/api/dialogue/state", "path": "choices", "len": 2}},
        {"input": {"keys": ["1"]}},
        {"events": {"types": ["dialogue_started", "dialogue_ended"], "ordered": True, "timeout": 2}},
    ]}, tmp_path)
    assert res["passed"] is True, res["failure"]
    assert restarted == [True]                               # cold start by default
    art = json.loads(Path(res["artifact"]).read_text(encoding="utf-8"))
    assert [s["kind"] for s in art["steps"]] == ["click", "wait", "assert", "input", "events"]
    assert [e["type"] for e in art["events"]] == ["dialogue_started", "dialogue_choice", "dialogue_ended"]


def test_a_direct_state_change_is_forbidden_and_fails(tmp_path):
    res, eng, _ = run({"name": "cheat", "restart": False, "steps": [
        {"fire_trigger": {"id": "open_door"}},
    ]}, tmp_path)
    assert res["passed"] is False
    assert res["forbidden"] == ["step_0"]
    assert eng.posts == []                                   # it never reached the engine


def test_a_click_that_lands_on_nothing_fails(tmp_path):
    res, _, _ = run({"restart": False, "steps": [{"click": {"screen": "hud", "id": "nothing"}}]}, tmp_path)
    assert res["passed"] is False and "did not land" in res["failure"]


def test_wait_times_out_and_events_out_of_order_fail(tmp_path):
    res, _, _ = run({"restart": False, "steps": [
        {"wait": {"get": "/api/dialogue/state", "path": "state", "equals": "choice", "timeout": 0.3}}]}, tmp_path)
    assert res["passed"] is False and "timed out" in res["failure"]
    res, _, _ = run({"restart": False, "steps": [
        {"click": {"screen": "hud", "id": "talk"}}, {"input": {"keys": ["1"]}},
        {"events": {"types": ["dialogue_ended", "dialogue_started"], "ordered": True, "timeout": 0.3}}]}, tmp_path)
    assert res["passed"] is False and "missing in order" in res["failure"]


def test_predicates_and_paths():
    data = {"a": {"b": [{"c": 3}]}, "s": "hello"}
    assert ar.get_path(data, "a.b.0.c") == 3
    assert ar.get_path(data, "a.x") is ar._MISSING
    assert ar.check(3, {"gte": 2, "lte": 3})[0]
    assert not ar.check("hello", {"contains": "z"})[0]
    assert ar.check(ar._MISSING, {"exists": False})[0]
