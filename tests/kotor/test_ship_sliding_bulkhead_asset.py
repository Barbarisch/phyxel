from pathlib import Path


ASSET = (
    Path(__file__).resolve().parents[2]
    / "resources"
    / "templates"
    / "architecture"
    / "door_ship_sliding_double.voxel"
)


def _parts_and_cells():
    current_part = None
    parts = {}
    interaction = None
    for raw in ASSET.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if line.startswith("# part:"):
            fields = line.removeprefix("# part:").split()
            current_part = fields[0]
            parts[current_part] = {"directive": fields[1:], "cells": set()}
        elif line.startswith("# interaction_point:"):
            interaction = line.removeprefix("# interaction_point:").split()
        elif line.startswith("S "):
            fields = line.split()
            assert len(fields) == 8
            assert current_part is not None
            px, py, pz, sx, sy, sz = map(int, fields[1:7])
            parts[current_part]["cells"].add(
                (px * 3 + sx, py * 3 + sy, pz * 3 + sz, fields[7])
            )
    return parts, interaction


def test_double_bulkhead_has_two_opposed_slide_parts():
    parts, _ = _parts_and_cells()
    assert list(parts) == ["left_leaf", "right_leaf"]
    assert parts["left_leaf"]["directive"] == ["slide=x-"]
    assert parts["right_leaf"]["directive"] == ["slide=x+"]


def test_double_bulkhead_is_thin_symmetric_and_non_overlapping():
    parts, _ = _parts_and_cells()
    left = parts["left_leaf"]["cells"]
    right = parts["right_leaf"]["cells"]
    assert len(left) == len(right) == 32
    assert {(x, y, z) for x, y, z, _ in left}.isdisjoint(
        {(x, y, z) for x, y, z, _ in right}
    )
    assert {x for x, _, _, _ in left} == set(range(2, 6))
    assert {x for x, _, _, _ in right} == set(range(6, 10))
    assert {y for _, y, _, _ in left | right} == set(range(2, 10))
    assert {z for _, _, z, _ in left | right} == {1}
    assert {material for *_, material in left | right} <= {
        "Steel",
        "Metal",
        "Slate",
        "Gold",
    }


def test_double_bulkhead_control_is_centered_on_the_seam():
    _, interaction = _parts_and_cells()
    assert interaction is not None
    assert interaction[:2] == ["bulkhead_control", "door_handle"]
    assert float(interaction[2]) == 2.0
    assert float(interaction[4]) == 0.5
