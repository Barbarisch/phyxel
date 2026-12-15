#!/usr/bin/env python3
"""Recenter existing grid-8 ship lights without rebuilding room structure.

The topology study's original fixtures were selected independently in global
32-cell tiles.  A corridor straddling a tile boundary therefore received two
rows of edge lights.  This tool treats the existing glow components as cadence
markers, finds the contiguous Steel footprint below each marker, and maps the
marker onto symmetric lanes across that footprint.  It changes only glow
records: old glow becomes MetalCeiling and the replacement panels are appended
as late template overrides.
"""

from __future__ import annotations

import argparse
import json
import math
import statistics
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable, Sequence


Cell = tuple[int, int, int]
XZ = tuple[int, int]
MARKER_BEGIN = "# centered_fixture_pass: begin"
MARKER_END = "# centered_fixture_pass: end"


@dataclass
class Template:
    path: Path
    lines: list[str]
    cells: dict[Cell, str]
    origin: Cell


@dataclass(frozen=True)
class Fixture:
    template: str
    orientation: str
    cells: frozenset[Cell]
    origin: Cell

    @property
    def center_x(self) -> float:
        return sum(cell[0] + self.origin[0] for cell in self.cells) / len(self.cells)

    @property
    def center_z(self) -> float:
        return sum(cell[2] + self.origin[2] for cell in self.cells) / len(self.cells)

    @property
    def long_center(self) -> float:
        return self.center_x if self.orientation == "x" else self.center_z

    @property
    def cross_center(self) -> float:
        return self.center_z if self.orientation == "x" else self.center_x


def _record_cells(parts: Sequence[str]) -> Iterable[tuple[Cell, str]]:
    if not parts or parts[0] not in {"V", "B"}:
        return
    if parts[0] == "V":
        x, y, z = map(int, parts[1:4])
        yield (x, y, z), parts[4]
        return
    x, y, z, sx, sy, sz = map(int, parts[1:7])
    material = parts[7]
    for dx in range(sx):
        for dy in range(sy):
            for dz in range(sz):
                yield (x + dx, y + dy, z + dz), material


def parse_template(path: Path) -> Template:
    lines = path.read_text(encoding="utf-8").splitlines()
    cells: dict[Cell, str] = {}
    origin: Cell | None = None
    for line in lines:
        if line.startswith("# world_origin_cells:"):
            origin = tuple(map(int, line.split()[-3:]))  # type: ignore[assignment]
        for cell, material in _record_cells(line.split()):
            cells[cell] = material
    if origin is None:
        raise ValueError(f"{path}: missing world_origin_cells")
    return Template(path=path, lines=lines, cells=cells, origin=origin)


def _components(cells: set[Cell]) -> list[set[Cell]]:
    left = set(cells)
    result: list[set[Cell]] = []
    while left:
        seed = left.pop()
        component = {seed}
        frontier = [seed]
        while frontier:
            x, y, z = frontier.pop()
            for neighbour in (
                (x - 1, y, z),
                (x + 1, y, z),
                (x, y, z - 1),
                (x, y, z + 1),
            ):
                if neighbour in left:
                    left.remove(neighbour)
                    component.add(neighbour)
                    frontier.append(neighbour)
        result.append(component)
    return result


def _runs(values: Iterable[int]) -> list[tuple[int, int]]:
    ordered = sorted(set(values))
    if not ordered:
        return []
    result: list[list[int]] = [[ordered[0], ordered[0]]]
    for value in ordered[1:]:
        if value == result[-1][1] + 1:
            result[-1][1] = value
        else:
            result.append([value, value])
    return [(start, end) for start, end in result]


def _nearest_run(runs: Sequence[tuple[int, int]], value: float) -> tuple[int, int] | None:
    if not runs:
        return None
    return min(
        runs,
        key=lambda run: 0.0 if run[0] <= value <= run[1] else min(abs(value - run[0]), abs(value - run[1])),
    )


def _nearest_floor(footprint: set[XZ], x: float, z: float) -> XZ | None:
    if not footprint:
        return None
    return min(footprint, key=lambda cell: ((cell[0] - x) ** 2 + (cell[1] - z) ** 2, cell))


def _run_length(footprint: set[XZ], point: XZ, axis: str) -> int:
    x, z = point
    values = (px for px, pz in footprint if pz == z) if axis == "x" else (pz for px, pz in footprint if px == x)
    value = x if axis == "x" else z
    run = _nearest_run(_runs(values), value)
    return 0 if run is None else run[1] - run[0] + 1


def _orientation(component: set[Cell], footprint: set[XZ]) -> str:
    xs = [cell[0] for cell in component]
    zs = [cell[2] for cell in component]
    extent_x = max(xs) - min(xs)
    extent_z = max(zs) - min(zs)
    cx = sum(xs) / len(xs)
    cz = sum(zs) / len(zs)
    floor = _nearest_floor(footprint, cx, cz)
    if floor is None:
        return "x" if extent_x >= extent_z else "z"
    run_x = _run_length(footprint, floor, "x")
    run_z = _run_length(footprint, floor, "z")
    if run_x != run_z:
        return "x" if run_x > run_z else "z"
    return "x" if extent_x >= extent_z else "z"


def _cross_run(
    footprint: set[XZ], orientation: str, long_value: float, cross_value: float
) -> tuple[int, int] | None:
    long_cell = round(long_value)
    if orientation == "x":
        values = (z for x, z in footprint if x == long_cell)
    else:
        values = (x for x, z in footprint if z == long_cell)
    return _nearest_run(_runs(values), cross_value)


def _lane_centers(run: tuple[int, int]) -> list[float]:
    start, end = run
    width = end - start + 1
    if width <= 64:
        count = 1
    else:
        count = max(2, round(width / 32))
    # Equal-width bins make every layout symmetric even when the room width is
    # not an exact multiple of the 32-cell longitudinal cadence.
    return [start + width * (index + 0.5) / count - 0.5 for index in range(count)]


def _offsets(limit: int) -> list[int]:
    result = [0]
    for value in range(1, limit + 1):
        result.extend((-value, value))
    return result


def _axis_cells(center: float, size: int) -> range:
    if size % 2:
        start = round(center) - size // 2
    else:
        start = math.floor(center) - size // 2 + 1
    return range(start, start + size)


def _fit_panel(
    footprint: set[XZ],
    ceiling: set[XZ],
    orientation: str,
    y: int,
    long_target: float,
    cross_target: float,
) -> frozenset[Cell] | None:
    preferred_cross = 4 if abs(cross_target - round(cross_target)) > 0.25 else 3
    sizes = [(7, preferred_cross), (5, preferred_cross), (3, preferred_cross), (3, 3), (1, 1)]
    for long_size, cross_size in sizes:
        for long_offset in _offsets(4):
            for cross_offset in _offsets(4):
                longs = _axis_cells(long_target + long_offset, long_size)
                crosses = _axis_cells(cross_target + cross_offset, cross_size)
                xz = (
                    {(long, cross) for long in longs for cross in crosses}
                    if orientation == "x"
                    else {(cross, long) for long in longs for cross in crosses}
                )
                if xz <= footprint and xz <= ceiling:
                    return frozenset((x, y, z) for x, z in xz)
    return None


def plan_template(template: Template) -> tuple[list[Fixture], list[str], int]:
    footprint = {(x, z) for (x, _y, z), material in template.cells.items() if material == "Steel"}
    ceiling_by_y: dict[int, set[XZ]] = {}
    for (x, y, z), material in template.cells.items():
        if material in {"MetalCeiling", "glow"}:
            ceiling_by_y.setdefault(y, set()).add((x, z))
    glow = {cell for cell, material in template.cells.items() if material == "glow"}
    components = _components(glow)
    candidates: list[tuple[set[Cell], str, int, float, float]] = []
    failures: list[str] = []
    for component in sorted(components, key=lambda item: min(item)):
        xs = [cell[0] for cell in component]
        ys = [cell[1] for cell in component]
        zs = [cell[2] for cell in component]
        y = round(sum(ys) / len(ys))
        cx = sum(xs) / len(xs)
        cz = sum(zs) / len(zs)
        orientation = _orientation(component, footprint)
        long_value = cx if orientation == "x" else cz
        cross_value = cz if orientation == "x" else cx
        run = _cross_run(footprint, orientation, long_value, cross_value)
        if run is None:
            failures.append(f"{template.path.name}: no footprint run below {cx:.1f},{y},{cz:.1f}")
            continue
        lane = min(_lane_centers(run), key=lambda value: (abs(value - cross_value), value))
        candidates.append((component, orientation, y, long_value, lane))

    # A local wall nib or doorway can shorten one cross-section without
    # changing the corridor's actual centerline.  Regularize nearby lanes to
    # their median so a row remains visually straight through those details.
    regularized: dict[int, float] = {}
    for orientation in ("x", "z"):
        indexed = sorted(
            ((index, item[4]) for index, item in enumerate(candidates) if item[1] == orientation),
            key=lambda pair: pair[1],
        )
        groups: list[list[tuple[int, float]]] = []
        for item in indexed:
            if not groups or item[1] - groups[-1][-1][1] > 8.0:
                groups.append([item])
            else:
                groups[-1].append(item)
        for group in groups:
            center = float(statistics.median(value for _index, value in group))
            for index, _value in group:
                regularized[index] = center

    fixtures: list[Fixture] = []
    seen: set[tuple[str, frozenset[Cell]]] = set()
    for index, (component, orientation, y, long_value, lane) in enumerate(candidates):
        xs = [cell[0] for cell in component]
        zs = [cell[2] for cell in component]
        cx = sum(xs) / len(xs)
        cz = sum(zs) / len(zs)
        panel = _fit_panel(
            footprint,
            ceiling_by_y.get(y, set()),
            orientation,
            y,
            long_value,
            regularized.get(index, lane),
        )
        if panel is None:
            failures.append(f"{template.path.name}: no centered fit below {cx:.1f},{y},{cz:.1f}")
            continue
        key = (orientation, panel)
        if key in seen:
            continue
        seen.add(key)
        fixtures.append(Fixture(template.path.name, orientation, panel, template.origin))
    return fixtures, failures, len(components)


def _cadence_error(value: float) -> float:
    remainder = (value - 16.0) % 32.0
    return min(remainder, 32.0 - remainder)


def deduplicate_joins(fixtures: Sequence[Fixture]) -> tuple[list[Fixture], list[tuple[Fixture, Fixture]]]:
    kept: list[Fixture] = []
    removed: list[tuple[Fixture, Fixture]] = []
    ordered = sorted(
        fixtures,
        key=lambda fixture: (
            _cadence_error(fixture.long_center),
            -len(fixture.cells),
            fixture.template,
            fixture.center_x,
            fixture.center_z,
        ),
    )
    for fixture in ordered:
        conflict = next(
            (
                other
                for other in kept
                if other.orientation == fixture.orientation
                and abs(other.cross_center - fixture.cross_center) <= 4.0
                and abs(other.long_center - fixture.long_center) < 24.0
            ),
            None,
        )
        if conflict is None:
            kept.append(fixture)
        else:
            removed.append((fixture, conflict))
    return kept, removed


def _without_generated_block(lines: Sequence[str]) -> list[str]:
    result: list[str] = []
    inside = False
    for line in lines:
        if line == MARKER_BEGIN:
            inside = True
            continue
        if line == MARKER_END:
            inside = False
            continue
        if not inside:
            result.append(line)
    if inside:
        raise ValueError("unterminated centered fixture block")
    return result


def _ceiling_line(line: str) -> str:
    parts = line.split()
    if parts and parts[0] in {"V", "B"} and parts[-1] == "glow":
        return line[: line.rfind("glow")] + "MetalCeiling"
    return line


def render_template(template: Template, fixtures: Sequence[Fixture]) -> str:
    base = [_ceiling_line(line) for line in _without_generated_block(template.lines)]
    while base and base[-1] == "":
        base.pop()
    base.extend(["", MARKER_BEGIN])
    for fixture in sorted(fixtures, key=lambda item: (min(item.cells), item.orientation)):
        xs = [cell[0] for cell in fixture.cells]
        ys = [cell[1] for cell in fixture.cells]
        zs = [cell[2] for cell in fixture.cells]
        x, y, z = min(xs), min(ys), min(zs)
        sx, sy, sz = max(xs) - x + 1, max(ys) - y + 1, max(zs) - z + 1
        if sx == sy == sz == 1:
            base.append(f"V {x} {y} {z} glow")
        else:
            base.append(f"B {x} {y} {z} {sx} {sy} {sz} glow")
    base.extend([MARKER_END, ""])
    return "\n".join(base)


def plan_directory(directory: Path) -> tuple[list[Template], list[Fixture], dict[str, object]]:
    templates = [parse_template(path) for path in sorted(directory.glob("*.voxel"))]
    all_fixtures: list[Fixture] = []
    failures: list[str] = []
    old_counts: dict[str, int] = {}
    local_counts: dict[str, int] = {}
    for template in templates:
        fixtures, template_failures, old_count = plan_template(template)
        all_fixtures.extend(fixtures)
        failures.extend(template_failures)
        old_counts[template.path.name] = old_count
        local_counts[template.path.name] = len(fixtures)
    kept, removed = deduplicate_joins(all_fixtures)
    final_counts = {template.path.name: 0 for template in templates}
    for fixture in kept:
        final_counts[fixture.template] += 1
    report: dict[str, object] = {
        "templates": len(templates),
        "old_fixture_components": sum(old_counts.values()),
        "local_centered_fixtures": len(all_fixtures),
        "final_centered_fixtures": len(kept),
        "join_duplicates_removed": len(removed),
        "failures": failures,
        "per_template": {
            name: {"old": old_counts[name], "local": local_counts[name], "final": final_counts[name]}
            for name in old_counts
        },
        "join_duplicate_samples": [
            {
                "removed": [item.template, round(item.center_x, 1), round(item.center_z, 1)],
                "kept": [other.template, round(other.center_x, 1), round(other.center_z, 1)],
            }
            for item, other in removed[:10]
        ],
    }
    return templates, kept, report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("template_dir", type=Path)
    parser.add_argument("--apply", action="store_true", help="rewrite the templates after a clean plan")
    args = parser.parse_args()
    templates, fixtures, report = plan_directory(args.template_dir)
    if args.apply:
        failures = report["failures"]
        if failures:
            raise SystemExit(f"refusing to write with {len(failures)} unsupported fixtures")
        by_template: dict[str, list[Fixture]] = {template.path.name: [] for template in templates}
        for fixture in fixtures:
            by_template[fixture.template].append(fixture)
        for template in templates:
            template.path.write_text(
                render_template(template, by_template[template.path.name]),
                encoding="utf-8",
                newline="\n",
            )
        report["applied"] = True
    else:
        report["applied"] = False
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
