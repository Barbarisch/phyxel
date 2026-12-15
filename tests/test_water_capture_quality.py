import pathlib
import sys


sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "tools"))

from water_sweep_clip import capture_quality


def test_rejects_the_existing_seven_fps_river_capture():
    verdict = capture_quality(frames=105, duration=14.1, expected_seconds=14.0)

    assert not verdict["ok"]
    assert verdict["actual_fps"] == 7.45
    assert "frames/sec" in verdict["reason"]


def test_accepts_a_complete_thirty_fps_capture():
    verdict = capture_quality(frames=420, duration=14.0, expected_seconds=14.0)

    assert verdict == {
        "ok": True,
        "frames": 420,
        "duration": 14.0,
        "actual_fps": 30.0,
        "reason": "",
    }
