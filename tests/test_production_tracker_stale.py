"""Feedback 2026-12-19 (EndarSpire2): a milestone flipped STALE by `sweep` stayed stale after a successful
re-validation (static or runtime) - only todo/in_progress were promoted to done."""
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts" / "mcp"))
import production_tracker as pt  # noqa: E402


def _project(tmp_path, milestones):
    (tmp_path / ".phyxel").mkdir()
    (tmp_path / ".phyxel" / "production.json").write_text(json.dumps({"milestones": milestones}))
    (tmp_path / "game.json").write_text(json.dumps({"world": {"type": "Empty"}}))
    return tmp_path


def test_a_passing_revalidation_clears_stale(tmp_path):
    proj = _project(tmp_path, {"world": {"status": "stale", "validated": "L4", "required": "L4",
                                         "note": "stale: validation inputs changed since validatedAt - re-validate",
                                         "hash": "old"}})
    prod = pt.load(proj)
    m = prod["milestones"]["world"]
    pt.apply_validation(proj, m, "world", {"ok": True, "reached": "L4", "evidence": "runtime: world renders"})
    assert m["status"] == "done"
    assert not str(m.get("note", "")).startswith("stale")
    assert m["hash"] != "old" and m.get("validatedAt")
    s = pt.summarize(prod)
    assert s["stale"] == [] and "world" in s["done"]


def test_a_passing_revalidation_below_the_required_depth_is_in_progress_not_stale(tmp_path):
    proj = _project(tmp_path, {"world": {"status": "stale", "validated": "L2", "required": "L4", "hash": "old",
                                         "note": "stale: inputs changed"}})
    m = pt.load(proj)["milestones"]["world"]
    pt.apply_validation(proj, m, "world", {"ok": True, "reached": "L2", "evidence": "static only"})
    assert m["status"] == "in_progress"


def test_a_failing_revalidation_leaves_it_stale(tmp_path):
    proj = _project(tmp_path, {"world": {"status": "stale", "validated": "L4", "required": "L4", "hash": "old"}})
    m = pt.load(proj)["milestones"]["world"]
    pt.apply_validation(proj, m, "world", {"ok": False, "reached": "L0", "evidence": "nothing renders"})
    assert m["status"] == "stale" and m["hash"] == "old"


def test_blocked_and_na_are_never_touched(tmp_path):
    for status in ("blocked", "n/a"):
        d = tmp_path / status.replace("/", "_")
        d.mkdir()
        proj = _project(d, {"world": {"status": status, "validated": "L4", "required": "L4"}})
        m = pt.load(proj)["milestones"]["world"]
        pt.apply_validation(proj, m, "world", {"ok": True, "reached": "L4", "evidence": "x"})
        assert m["status"] == status
