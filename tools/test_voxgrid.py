#!/usr/bin/env python3
"""Tests for the 1/8 m generator path (docs/VoxelFoundationPlan.md §7a): voxgrid's emitter and tree_forge --grid 8.

Run: python -m pytest tools/test_voxgrid.py -q
"""

import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import voxgrid as vg  # noqa: E402

REPO = os.path.dirname(HERE)


def _random_canvas(seed, n=4000, span=20, mats=("Log", "Leaf", "Stone")):
    rng = random.Random(seed)
    gv = vg.GridVoxels(8)
    for _ in range(n):
        gv.set(rng.randrange(-span, span), rng.randrange(0, span), rng.randrange(-span, span), rng.choice(mats))
    # plus a solid box so merging has something to do
    for x in range(5):
        for y in range(3):
            for z in range(7):
                gv.set(x + 30, y, z, "Stone")
    return gv


def test_emit_parse_roundtrip_is_exact():
    for seed in range(5):
        gv = _random_canvas(seed)
        lines, (nboxes, ncells), _ = vg.emit_grid(gv)
        n, cells = vg.parse_grid(lines)
        assert n == 8
        ox = min(k[0] for k in gv.v); oy = min(k[1] for k in gv.v); oz = min(k[2] for k in gv.v)
        want = {(x - ox, y - oy, z - oz): m for (x, y, z), m in gv.v.items()}
        assert cells == want
        assert ncells == len(want) and nboxes <= ncells


def test_boxes_never_overlap():
    gv = _random_canvas(9)
    lines, _, _ = vg.emit_grid(gv)
    seen = set()
    for ln in lines[1:]:
        t = ln.split()
        x, y, z = map(int, t[1:4])
        sx, sy, sz = (1, 1, 1) if t[0] == "V" else tuple(map(int, t[4:7]))
        for i in range(sx):
            for j in range(sy):
                for k in range(sz):
                    c = (x + i, y + j, z + k)
                    assert c not in seen, f"cell {c} covered twice"
                    seen.add(c)


def test_solid_box_is_one_line():
    gv = vg.GridVoxels(8)
    for x in range(8):
        for y in range(8):
            for z in range(8):
                gv.set(x, y, z, "Stone")
    lines, (nboxes, ncells), bounds = vg.emit_grid(gv)
    assert lines == ["# grid: 8", "B 0 0 0 8 8 8 Stone"]
    assert (nboxes, ncells, bounds) == (1, 512, (8, 8, 8))


def test_emit_is_deterministic():
    a = vg.emit_grid(_random_canvas(3))[0]
    b = vg.emit_grid(_random_canvas(3))[0]
    assert a == b


def _strip_cr(path):
    with open(path, "rb") as f:
        return f.read().replace(b"\r\n", b"\n")

# (TreeSystemPlan phase 6: the tree cases -- the Python tree algorithm baking through voxgrid -- were deleted with it;
#  the engine's C++ forge is tested in tests/core/FloraForgeTest.cpp)
