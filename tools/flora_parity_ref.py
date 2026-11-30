#!/usr/bin/env python3
"""Reference statistics for the phase-1a parity test (docs/TreeSystemPlan.md §6 1a): runs tools/tree_forge.py --grid 8
over every tools/forge_library.json entry for K seeds (seed, seed+1, ...; giants h >= 24 get one seed for cost) and
writes docs/evidence/flora/p1a_python_stats.json. Stats use tools/flora_g8_measure.py's definitions.
Run: python tools/flora_parity_ref.py [--seeds 5]
"""

import argparse
import json
import math
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import tree_forge  # noqa: E402

OUT = os.path.join(os.path.dirname(HERE), "docs", "evidence", "flora", "p1a_python_stats.json")


def _wood(m):
    return m.startswith("Log") or m == "enchanted_log"


def stats(cells, nodes):
    y0 = min(k[1] for k in cells)
    wood = [k for k, m in cells.items() if _wood(m)]
    ring = [k for k in wood if k[1] == y0 + 12] or [k for k in wood if k[1] == y0]
    sx = sum(k[0] for k in ring) / len(ring)
    sz = sum(k[2] for k in ring) / len(ring)
    leaf = [k for k, m in cells.items() if not _wood(m)]
    return {"H": (max(k[1] for k in cells) - y0 + 1) / 8.0,
            "reach": max(math.hypot(k[0] + .5 - sx, k[2] + .5 - sz) for k in cells) / 8.0,
            "leaf_base": (min(k[1] for k in leaf) - y0) / 8.0 if leaf else -1,
            "cells": len(cells), "wood": len(wood), "leaf": len(leaf), "nodes": nodes}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seeds", type=int, default=5)
    a = ap.parse_args()
    lib = json.load(open(os.path.join(HERE, "forge_library.json"), encoding="utf-8"))
    out = {"generated_by": "tools/flora_parity_ref.py (tree_forge.py --grid 8)", "entries": {}}
    for e in lib:
        e = {k: v for k, v in e.items() if not k.startswith("_")}
        name = e.pop("name")
        k = 1 if e["height"] >= 24 else a.seeds
        runs = []
        for s in range(k):
            ee = dict(e, seed=e["seed"] + s, grid=8)
            t0 = time.time()
            mv, nn = tree_forge.build_tree(**ee)
            runs.append(dict(stats(mv.v, nn), seconds=round(time.time() - t0, 3)))
        out["entries"][name] = {"entry": dict(e, name=name), "runs": runs}
        print(name, k, runs[0]["cells"], flush=True)
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        json.dump(out, f, indent=1, sort_keys=True)
        f.write("\n")


if __name__ == "__main__":
    main()
