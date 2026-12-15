from pathlib import Path

from tools.kotor.center_kotor_fixtures import (
    MARKER_BEGIN,
    MARKER_END,
    Template,
    plan_template,
    render_template,
)


def _template(cells):
    return Template(Path("corridor.voxel"), [], cells, (0, 0, 0))


def test_two_tiled_edge_rows_collapse_to_one_centered_corridor_row():
    cells = {}
    for x in range(64):
        for z in range(44):
            cells[(x, 0, z)] = "Steel"
            cells[(x, 24, z)] = "MetalCeiling"
    for center_x in (16, 48):
        for x in range(center_x - 3, center_x + 4):
            for z in (1, 2, 3, 33, 34, 35):
                cells[(x, 24, z)] = "glow"

    fixtures, failures, old_count = plan_template(_template(cells))

    assert failures == []
    assert old_count == 4
    assert len(fixtures) == 2
    assert {tuple(sorted({cell[2] for cell in fixture.cells})) for fixture in fixtures} == {
        (20, 21, 22, 23)
    }
    assert {round(fixture.center_x) for fixture in fixtures} == {16, 48}


def test_floor_direction_overrides_a_misoriented_old_panel():
    cells = {}
    for x in range(64):
        for z in range(44):
            cells[(x, 0, z)] = "Steel"
            cells[(x, 24, z)] = "MetalCeiling"
    # The old room-wide heuristic made this panel long in Z even though the
    # local footprint is plainly an X-running corridor.
    for x in range(15, 18):
        for z in range(1, 8):
            cells[(x, 24, z)] = "glow"

    fixtures, failures, _old_count = plan_template(_template(cells))

    assert failures == []
    assert len(fixtures) == 1
    assert fixtures[0].orientation == "x"
    assert {cell[2] for cell in fixtures[0].cells} == {20, 21, 22, 23}


def test_wide_room_keeps_separate_symmetric_fixture_lanes():
    cells = {}
    for x in range(128):
        for z in range(128):
            cells[(x, 0, z)] = "Steel"
            cells[(x, 24, z)] = "MetalCeiling"
    for center_z in (8, 40, 72, 104):
        for x in range(13, 20):
            for z in range(center_z - 1, center_z + 2):
                cells[(x, 24, z)] = "glow"

    fixtures, failures, _old_count = plan_template(_template(cells))

    assert failures == []
    assert len(fixtures) == 4
    centers = sorted(fixture.center_z for fixture in fixtures)
    assert centers[0] + centers[-1] == 127
    assert centers[1] + centers[-2] == 127


def test_render_changes_only_old_glow_material_and_appends_override_block():
    template = Template(
        Path("room.voxel"),
        [
            "# grid: 8",
            "# world_origin_cells: 0 0 0",
            "B 0 0 0 8 1 8 Steel",
            "B 0 24 0 8 1 8 MetalCeiling",
            "B 1 24 1 3 1 3 glow",
        ],
        {},
        (0, 0, 0),
    )
    fixture = type("FixtureLike", (), {"cells": frozenset((x, 24, z) for x in range(1, 4) for z in range(2, 5)), "orientation": "x"})()

    rendered = render_template(template, [fixture])

    assert "B 0 0 0 8 1 8 Steel" in rendered
    assert "B 1 24 1 3 1 3 MetalCeiling" in rendered
    assert "B 1 24 2 3 1 3 glow" in rendered
    assert rendered.count(MARKER_BEGIN) == 1
    assert rendered.count(MARKER_END) == 1
