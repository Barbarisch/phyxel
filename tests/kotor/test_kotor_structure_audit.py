from pathlib import Path

from tools.kotor.center_kotor_fixtures import Template
from tools.kotor.kotor_structure_audit import Room, plan_single_ceiling, render_template


def _room(name, origin, floor_x, ceiling, width=4):
    cells = {}
    for x in range(floor_x, floor_x + width):
        cells[(x, 0, 0)] = "Steel"
        cells[(x, ceiling, 0)] = "MetalCeiling"
        cells[(x, ceiling + 2, 0)] = "MetalCeiling"
    for y in range(ceiling + 3):
        cells[(floor_x - 1, y, 0)] = "Metal"
    template = Template(Path(f"{name}.voxel"), [], cells, (0, 0, 0))
    return Room(name, template, origin, {(x, 0): 0 for x in range(floor_x, floor_x + width)}, ceiling, cells)


def test_plan_removes_caps_trims_walls_and_seals_unequal_join():
    low = _room("low", (0, 0, 0), 0, 8, width=5)
    high = _room("high", (3, 0, 0), 0, 12, width=5)

    desired, report = plan_single_ceiling([low, high])

    assert report["before"]["redundant_cap_cells"] == 10
    assert report["before"]["stacked_ceiling_columns"] == 2
    assert report["after"] == {
        "redundant_cap_cells": 0,
        "wall_cells_above_ceiling": 0,
        "multi_plane_rooms": [],
        "stacked_ceiling_columns": 0,
        "stacked_ceiling_samples": [],
        "unsealed_join_cells": 0,
        "unsealed_samples": [],
    }
    assert report["joins"][0]["height_difference"] == 4
    assert report["joins"][0]["closure_cells"] == 3
    assert desired["high"][(2, 9, 0)] == "Metal"
    assert desired["high"][(2, 11, 0)] == "Metal"
    assert (0, 12, 0) not in desired["high"]
    assert (1, 12, 0) not in desired["high"]
    assert (0, 14, 0) not in desired["high"]


def test_render_keeps_header_and_single_ceiling_semantics():
    room = _room("room", (0, 0, 0), 0, 8)
    room.template.lines = [
        "# grid: 8",
        "# world_origin_cells: 10 20 30",
        "# bounds_cells: 5 11 1",
        "",
        "B 0 0 0 4 1 1 Steel",
    ]
    desired, _report = plan_single_ceiling([room])
    text = render_template(room.template, desired["room"])

    assert "# structural_pass: single-ceiling-v1" in text
    assert "# world_origin_cells: 10 20 30" in text
    assert text.count("MetalCeiling") == 1
