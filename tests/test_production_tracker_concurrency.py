"""Feedback 2027-01-01 (EndarSpire2): concurrent production calls in one MCP session lost each other's changes -
a runtime validation saved the whole tracker it had read before its (slow) validators ran."""
import json
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts" / "mcp"))
import production_tracker as pt  # noqa: E402
import production_runtime as prt  # noqa: E402


def _project(tmp_path):
    (tmp_path / ".phyxel").mkdir()
    ms = {n: {"status": "todo", "required": "L1"} for n in ("world", "main_menu", "credits")}
    (tmp_path / ".phyxel" / "production.json").write_text(json.dumps({"milestones": ms}))
    (tmp_path / "game.json").write_text(json.dumps({"world": {"type": "Empty"}}))
    return tmp_path


def test_a_slow_runtime_validation_keeps_changes_made_while_it_ran(tmp_path, monkeypatch):
    proj = _project(tmp_path)
    started, release = threading.Event(), threading.Event()

    def slow_world(_base):
        started.set()
        release.wait(5)
        return {"ok": True, "reached": "L1", "evidence": "runtime: world renders"}

    monkeypatch.setattr(prt, "engine_project", lambda base: {"project_dir": str(proj)})
    monkeypatch.setattr(prt, "_target_matches", lambda loaded, d: (True, ""))
    monkeypatch.setitem(prt.RUNTIME_REGISTRY, "world", slow_world)
    t = threading.Thread(target=prt.run, args=(proj, "http://x", "world"))
    t.start()
    assert started.wait(5)
    # While the validator runs, another call finishes two other milestones.
    pt.handle("set", proj, {"milestone": "main_menu", "status": "done"})
    pt.handle("set", proj, {"milestone": "credits", "status": "done"})
    release.set()
    t.join(10)
    ms = pt.load(proj)["milestones"]
    assert ms["main_menu"]["status"] == "done", ms["main_menu"]
    assert ms["credits"]["status"] == "done", ms["credits"]
    assert ms["world"]["status"] == "done", ms["world"]


def test_concurrent_sets_all_land(tmp_path):
    proj = _project(tmp_path)
    names = ["world", "main_menu", "credits"]
    threads = [threading.Thread(target=pt.handle, args=("set", proj, {"milestone": n, "status": "done"})) for n in names]
    for th in threads: th.start()
    for th in threads: th.join(10)
    ms = pt.load(proj)["milestones"]
    assert all(ms[n]["status"] == "done" for n in names), ms
