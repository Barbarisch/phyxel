"""perf_target must be judged on a settled multi-frame window, not one frame after load.

EndarSpire2 (2026-12-25): production validate read 58 FPS once and completed perf_target; the
same scene settled at 28 FPS a few seconds later.
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts" / "mcp"))
import production_runtime as pr  # noqa: E402


def _engine(monkeypatch, series):
    """Each engine_timing read returns the next fps from `series` (last value repeats)."""
    reads = {"n": 0}

    def fake_get(base, path, timeout=8):
        if path != "/api/debug/engine_timing":
            return None
        i = min(reads["n"], len(series) - 1)
        reads["n"] += 1
        return {"fps": series[i]}

    monkeypatch.setattr(pr, "_get", fake_get)
    if hasattr(pr.rv_perf, "sleep"):
        monkeypatch.setattr(pr.rv_perf, "sleep", lambda s: None)
    pr.rv_perf.target = None
    return reads


def test_a_fast_first_frame_does_not_pass_a_slow_settled_scene(monkeypatch):
    _engine(monkeypatch, [58.0, 28.0])
    v = pr.rv_perf("http://127.0.0.1:1")
    assert v["ok"] is False, v
    assert "median 28" in v["evidence"], v


def test_a_steady_scene_above_target_passes_and_reports_the_window(monkeypatch):
    reads = _engine(monkeypatch, [61.0, 59.0, 60.0, 62.0, 58.0, 60.0])
    v = pr.rv_perf("http://127.0.0.1:1")
    assert v["ok"] is True and v["reached"] == "L4", v
    for word in ("median", "min", "max", "window", "settle"):
        assert word in v["evidence"], v
    assert reads["n"] >= 6


def test_one_stall_does_not_fail_an_otherwise_fast_scene(monkeypatch):
    _engine(monkeypatch, [60.0, 60.0, 12.0] + [60.0] * 10)
    v = pr.rv_perf("http://127.0.0.1:1")
    assert v["ok"] is True, v
    assert "min 12" in v["evidence"], v
