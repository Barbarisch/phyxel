#!/usr/bin/env python3
"""Audit and optimize the Endar Spire topology shell as a global invariant.

The tool operates on every project-local grid-8 room template referenced by
game.json. Its single-ceiling transform removes redundant upper caps, trims
boundary walls above the retained interior ceiling, and adds only the minimum
vertical closure cells required where contacting rooms have unequal ceiling
heights. Dry-run is the default; applying requires a verified project backup.
"""

from __future__ import annotations

import argparse
import json
from dataclasses import dataclass
from collections import defaultdict
from itertools import combinations
from pathlib import Path
from typing import Iterable

try:
    from tools.kotor.center_kotor_fixtures import Cell, Template, parse_template
except ModuleNotFoundError as exc:
    if exc.name != "tools":
        raise
    # Direct execution puts tools/ rather than the repository root on sys.path.
    from center_kotor_fixtures import Cell, Template, parse_template


XZ = tuple[int, int]
NEIGHBOURS: tuple[XZ, ...] = ((-1, 0), (1, 0), (0, -1), (0, 1))


@dataclass
class Room:
    name: str
    template: Template
    origin: Cell
    floor: dict[XZ, int]
    ceiling_local: int
    cells: dict[Cell, str]

    @property
    def ceiling_world(self) -> int:
        return self.origin[1] + self.ceiling_local

    @property
    def floor_world_xz(self) -> set[XZ]:
        return {(x + self.origin[0], z + self.origin[2]) for x, z in self.floor}


def _floor(cells: dict[Cell, str]) -> dict[XZ, int]:
    result: dict[XZ, int] = {}
    for (x, y, z), material in cells.items():
        if material == "Steel":
            result[(x, z)] = max(y, result.get((x, z), y))
    return result


def _primary_ceiling(cells: dict[Cell, str]) -> int:
    glow_y = {y for (_x, y, _z), material in cells.items() if material == "glow"}
    ceiling_y = {
        y for (_x, y, _z), material in cells.items() if material in {"MetalCeiling", "glow"}
    }
    if not ceiling_y:
        raise ValueError("room has no authored ceiling")
    if len(glow_y) > 1:
        raise ValueError(f"lights occupy multiple ceiling elevations: {sorted(glow_y)}")
    primary = next(iter(glow_y)) if glow_y else min(ceiling_y)
    if primary != min(ceiling_y):
        raise ValueError(f"lights are not on the lowest ceiling plane: {sorted(ceiling_y)}")
    return primary


def load_rooms(project_dir: Path) -> tuple[dict, list[Room]]:
    definition = json.loads((project_dir / "game.json").read_text(encoding="utf-8"))
    rooms: list[Room] = []
    for structure in definition.get("structures", []):
        path_value = structure.get("path", "")
        if not path_value.startswith("templates_g8/kotor_rooms/"):
            continue
        path = project_dir / "resources" / path_value
        template = parse_template(path)
        origin = tuple(round(float(structure["position"][axis]) * 8) for axis in "xyz")
        cells = dict(template.cells)
        rooms.append(
            Room(
                name=str(structure["template"]),
                template=template,
                origin=origin,  # type: ignore[arg-type]
                floor=_floor(cells),
                ceiling_local=_primary_ceiling(cells),
                cells=cells,
            )
        )
    if not rooms:
        raise ValueError("game.json references no project-local kotor room templates")
    return definition, rooms


def _contact(low: Room, high: Room) -> tuple[set[XZ], set[XZ]]:
    low_floor = low.floor_world_xz
    high_floor = high.floor_world_xz
    overlap = low_floor & high_floor
    if overlap:
        boundary = {
            point
            for point in high_floor - low_floor
            if any((point[0] + dx, point[1] + dz) in overlap for dx, dz in NEIGHBOURS)
        }
        return overlap, boundary
    boundary = {
        point
        for point in high_floor
        if any((point[0] + dx, point[1] + dz) in low_floor for dx, dz in NEIGHBOURS)
    }
    return set(), boundary


def _global_overlay(rooms: Iterable[Room], cells_by_name: dict[str, dict[Cell, str]]) -> dict[Cell, str]:
    world: dict[Cell, str] = {}
    for room in rooms:
        ox, oy, oz = room.origin
        for (x, y, z), material in cells_by_name[room.name].items():
            world[(x + ox, y + oy, z + oz)] = material
    return world


def _stacked_ceiling_columns(
    rooms: Iterable[Room], cells_by_name: dict[str, dict[Cell, str]]
) -> dict[XZ, set[int]]:
    levels: dict[XZ, set[int]] = defaultdict(set)
    for room in rooms:
        ox, oy, oz = room.origin
        for (x, y, z), material in cells_by_name[room.name].items():
            if (
                material in {"MetalCeiling", "glow"}
                and y + oy == room.ceiling_world
            ):
                levels[(x + ox, z + oz)].add(y + oy)
    return {point: ys for point, ys in levels.items() if len(ys) > 1}


def plan_single_ceiling(rooms: list[Room]) -> tuple[dict[str, dict[Cell, str]], dict[str, object]]:
    desired = {room.name: dict(room.cells) for room in rooms}
    per_room: dict[str, dict[str, int]] = {}
    total_caps = 0
    total_wall_overbuild = 0
    for room in rooms:
        cells = desired[room.name]
        cap_cells = [
            cell
            for cell, material in cells.items()
            if material == "MetalCeiling" and cell[1] > room.ceiling_local
        ]
        wall_cells = [
            cell
            for cell, material in cells.items()
            if material == "Metal" and cell[1] > room.ceiling_local
        ]
        for cell in cap_cells + wall_cells:
            cells.pop(cell, None)
        total_caps += len(cap_cells)
        total_wall_overbuild += len(wall_cells)
        per_room[room.name] = {
            "ceiling_world": room.ceiling_world,
            "redundant_cap_cells": len(cap_cells),
            "wall_cells_above_ceiling": len(wall_cells),
            "floor_columns": len(room.floor),
            "overlap_ceiling_cells_removed": 0,
        }

    joins: list[dict[str, object]] = []
    closure_cells: set[Cell] = set()
    closure_owner: dict[Cell, Room] = {}
    overlap_ceiling_cells_removed = 0
    for first, second in combinations(rooms, 2):
        low, high = (
            (first, second)
            if first.ceiling_world <= second.ceiling_world
            else (second, first)
        )
        overlap, boundary = _contact(low, high)
        if not overlap and not boundary:
            continue
        removed_from_high = 0
        if high.ceiling_world != low.ceiling_world:
            high_cells = desired[high.name]
            for wx, wz in overlap:
                local = (wx - high.origin[0], high.ceiling_local, wz - high.origin[2])
                if high_cells.get(local) in {"MetalCeiling", "glow"}:
                    del high_cells[local]
                    removed_from_high += 1
        overlap_ceiling_cells_removed += removed_from_high
        per_room[high.name]["overlap_ceiling_cells_removed"] += removed_from_high
        difference = high.ceiling_world - low.ceiling_world
        planned = 0
        if difference > 1:
            for x, z in boundary:
                for y in range(low.ceiling_world + 1, high.ceiling_world):
                    cell = (x, y, z)
                    closure_cells.add(cell)
                    closure_owner[cell] = high
                    planned += 1
        joins.append(
            {
                "low": low.name,
                "high": high.name,
                "low_ceiling": low.ceiling_world,
                "high_ceiling": high.ceiling_world,
                "height_difference": difference,
                "overlap_columns": len(overlap),
                "boundary_columns": len(boundary),
                "overlap_ceiling_cells_removed": removed_from_high,
                "closure_cells": planned,
            }
        )

    added_closures = 0
    for (wx, wy, wz), owner in closure_owner.items():
        ox, oy, oz = owner.origin
        local = (wx - ox, wy - oy, wz - oz)
        if local not in desired[owner.name]:
            desired[owner.name][local] = "Metal"
            added_closures += 1

    before_world = _global_overlay(rooms, {room.name: room.cells for room in rooms})
    after_world = _global_overlay(rooms, desired)
    before_stacked = _stacked_ceiling_columns(
        rooms, {room.name: room.cells for room in rooms}
    )
    after_stacked = _stacked_ceiling_columns(rooms, desired)
    remaining_caps = 0
    remaining_wall_overbuild = 0
    multi_plane_rooms: list[str] = []
    for room in rooms:
        cells = desired[room.name]
        planes = {
            y for (_x, y, _z), material in cells.items() if material in {"MetalCeiling", "glow"}
        }
        if planes != {room.ceiling_local}:
            multi_plane_rooms.append(room.name)
        remaining_caps += sum(
            material == "MetalCeiling" and y > room.ceiling_local
            for (_x, y, _z), material in cells.items()
        )
        remaining_wall_overbuild += sum(
            material == "Metal" and y > room.ceiling_local
            for (_x, y, _z), material in cells.items()
        )
    unsealed = sorted(cell for cell in closure_cells if cell not in after_world)
    report: dict[str, object] = {
        "rooms": len(rooms),
        "before": {
            "occupied_world_cells": len(before_world),
            "redundant_cap_cells": total_caps,
            "wall_cells_above_ceiling": total_wall_overbuild,
            "stacked_ceiling_columns": len(before_stacked),
        },
        "plan": {
            "room_contacts": len(joins),
            "different_height_contacts": sum(
                join["height_difference"] != 0 for join in joins
            ),
            "closure_cells": len(closure_cells),
            "closure_cells_added": added_closures,
            "overlap_ceiling_cells_removed": overlap_ceiling_cells_removed,
            "occupied_world_cells": len(after_world),
            "net_world_cells": len(after_world) - len(before_world),
        },
        "after": {
            "redundant_cap_cells": remaining_caps,
            "wall_cells_above_ceiling": remaining_wall_overbuild,
            "multi_plane_rooms": multi_plane_rooms,
            "stacked_ceiling_columns": len(after_stacked),
            "stacked_ceiling_samples": [
                [x, z, sorted(ys)]
                for (x, z), ys in sorted(after_stacked.items())[:10]
            ],
            "unsealed_join_cells": len(unsealed),
            "unsealed_samples": [list(cell) for cell in unsealed[:10]],
        },
        "per_room": per_room,
        "joins": joins,
    }
    return desired, report


def _greedy_boxes(cells: dict[Cell, str]) -> list[tuple[int, int, int, int, int, int, str]]:
    left = dict(cells)
    boxes: list[tuple[int, int, int, int, int, int, str]] = []
    for x, y, z in sorted(cells, key=lambda point: (point[1], point[0], point[2])):
        if (x, y, z) not in left:
            continue
        material = left[(x, y, z)]
        size_z = 1
        while left.get((x, y, z + size_z)) == material:
            size_z += 1

        def row_free(xx: int, yy: int) -> bool:
            return all(left.get((xx, yy, z + dz)) == material for dz in range(size_z))

        size_y = 1
        while row_free(x, y + size_y):
            size_y += 1

        def slab_free(xx: int) -> bool:
            return all(row_free(xx, y + dy) for dy in range(size_y))

        size_x = 1
        while slab_free(x + size_x):
            size_x += 1
        for dx in range(size_x):
            for dy in range(size_y):
                for dz in range(size_z):
                    del left[(x + dx, y + dy, z + dz)]
        boxes.append((x, y, z, size_x, size_y, size_z, material))
    return boxes


def render_template(template: Template, cells: dict[Cell, str]) -> str:
    header: list[str] = []
    for line in template.lines:
        parts = line.split()
        if parts and parts[0] in {"V", "B"}:
            break
        if line.startswith("# structural_pass:"):
            continue
        header.append(line)
    while header and not header[-1]:
        header.pop()
    bounds = tuple(max(cell[axis] for cell in cells) + 1 for axis in range(3))
    header = [
        f"# bounds_cells: {bounds[0]} {bounds[1]} {bounds[2]}"
        if line.startswith("# bounds_cells:")
        else line
        for line in header
    ]
    header.extend(["# structural_pass: single-ceiling-v1", ""])
    lines = list(header)
    for x, y, z, sx, sy, sz, material in _greedy_boxes(cells):
        if sx == sy == sz == 1:
            lines.append(f"V {x} {y} {z} {material}")
        else:
            lines.append(f"B {x} {y} {z} {sx} {sy} {sz} {material}")
    return "\n".join(lines) + "\n"


def _after_is_clean(report: dict[str, object]) -> bool:
    after = report["after"]
    assert isinstance(after, dict)
    return (
        after["redundant_cap_cells"] == 0
        and after["wall_cells_above_ceiling"] == 0
        and after["multi_plane_rooms"] == []
        and after["stacked_ceiling_columns"] == 0
        and after["unsealed_join_cells"] == 0
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project_dir", type=Path)
    parser.add_argument("--apply", action="store_true")
    parser.add_argument(
        "--backup-dir",
        type=Path,
        help="Required with --apply; must already contain a complete project backup",
    )
    args = parser.parse_args()
    project_dir = args.project_dir.resolve()
    _definition, rooms = load_rooms(project_dir)
    desired, report = plan_single_ceiling(rooms)
    if not _after_is_clean(report):
        raise SystemExit("refusing to write: predicted result violates the single-ceiling contract")
    if args.apply:
        if args.backup_dir is None:
            raise SystemExit("--apply requires --backup-dir")
        backup = args.backup_dir.resolve()
        if backup == project_dir or not (backup / "game.json").is_file():
            raise SystemExit("backup directory is missing a complete game.json project copy")
        changed = 0
        for room in rooms:
            rendered = render_template(room.template, desired[room.name])
            if rendered != room.template.path.read_text(encoding="utf-8"):
                room.template.path.write_text(rendered, encoding="utf-8", newline="\n")
                changed += 1
        report["applied"] = True
        report["templates_written"] = changed
        report["backup_dir"] = str(backup)
    else:
        report["applied"] = False
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
