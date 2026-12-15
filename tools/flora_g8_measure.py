#!/usr/bin/env python3
"""Measures the committed resources/templates_g8/nature forge templates -- the look the flora generator must keep
(docs/TreeSystemPlan.md goal 1). Per template: height H (m), crown reach from the stem (m; the horizontal distance from
the stem centre at 1.5 m above the lowest cell to the farthest cell, roots included), and the lowest leaf cell (m).
Feeds tools/tree_growth_data.py (forge look anchors + the §3.7 margin). Run: python tools/flora_g8_measure.py
"""

import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from voxgrid import parse_grid  # noqa: E402

G8_DIR = os.path.join(os.path.dirname(HERE), "resources", "templates_g8", "nature")


def _is_wood(m):
    return m.startswith("Log") or m == "enchanted_log"


def measure(name):
    with open(os.path.join(G8_DIR, name + ".voxel"), encoding="utf-8") as f:
        n, cells = parse_grid(f.read().splitlines())
    wood = [k for k, m in cells.items() if _is_wood(m)]
    leaf = [k for k, m in cells.items() if not _is_wood(m)]
    y0 = min(k[1] for k in cells)
    ring = [k for k in wood if k[1] == y0 + 12] or [k for k in wood if k[1] == y0]
    sx = sum(k[0] for k in ring) / len(ring)
    sz = sum(k[2] for k in ring) / len(ring)
    h = (max(k[1] for k in cells) - y0 + 1) / n
    reach = max(math.hypot(k[0] + .5 - sx, k[2] + .5 - sz) for k in cells) / n
    base = (min(k[1] for k in leaf) - y0) / n if leaf else None
    return {"H": round(h, 2), "reach": round(reach, 2), "leaf_base": None if base is None else round(base, 2),
            "cells": len(cells)}


def all_templates():
    return sorted(f[:-6] for f in os.listdir(G8_DIR) if f.startswith("forge_") and f.endswith(".voxel"))


if __name__ == "__main__":
    for t in all_templates():
        print(t, measure(t))
