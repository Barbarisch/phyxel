import sys
from pathlib import Path

import pytest


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "kotor"))
import probe_kotor_loot


def test_item_counts_collapses_slots_and_accepts_legacy_item_key():
    inventory = {"slots": [
        {"material": "health_potion", "count": 2},
        {"item": "short_sword", "count": 1},
        {"item_id": "health_potion", "count": 3},
    ]}
    assert probe_kotor_loot.item_counts(inventory) == {
        "health_potion": 5,
        "short_sword": 1,
    }


def test_find_container_uses_authored_stable_id():
    response = {"containers": [
        {"id": "other", "object_id": 7},
        {"id": "opening_footlocker", "object_id": 41},
    ]}
    found = probe_kotor_loot.find_container(response, "opening_footlocker")
    assert found["object_id"] == 41
    assert probe_kotor_loot.find_container(response, "missing") is None


def test_approach_point_stops_short_on_player_target_line():
    assert probe_kotor_loot.approach_point((5.0, 0.0), (0.0, 0.0), 2.0) == (2.0, 0.0)
    assert probe_kotor_loot.approach_point((1.0, 0.0), (0.0, 0.0), 2.0) == (1.0, 0.0)
    assert probe_kotor_loot.approach_point((3.0, 4.0), (0.0, 0.0), 2.0) == pytest.approx(
        (1.2, 1.6)
    )
