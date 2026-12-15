#!/usr/bin/env python3
"""Per-entry parity margins, C++ forge vs Python forge (docs/TreeSystemPlan.md phase 1a).
Runs build/Release/phyxel_floraforge.exe --batch tools/forge_library.json --seeds 5 and compares against
docs/evidence/flora/p1a_python_stats.json with the FloraForgeTest tolerances (means; node count by median).
Run: python tools/flora_parity_margins.py > docs/evidence/flora/p1a_parity_margins.txt
"""
import json
import os
import statistics
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
ref = json.load(open(os.path.join(REPO, "docs", "evidence", "flora", "p1a_python_stats.json"), encoding="utf-8"))
exe = os.path.join(REPO, "build", "Release", "phyxel_floraforge.exe")
out = subprocess.run([exe, "--batch", os.path.join(HERE, "forge_library.json"), "--seeds", "5"], cwd=REPO,
                     capture_output=True, text=True, check=True).stdout
cpp = {}
for r in json.loads(out):
    cpp.setdefault(r["name"], []).append(r)

print("entry                      dH%    dR%    dC%    dN%(median)  dL(abs)  worst/tol")
worst_all = 0
for name, e in ref["entries"].items():
    py = e["runs"]
    k = len(py)
    c = cpp[name][:k]
    giant = e["entry"]["height"] >= 24
    m = lambda rs, f: sum(f(x) for x in rs) / len(rs)
    pH, cH = m(py, lambda x: x["H"]), m(c, lambda x: x["H"])
    pR, cR = m(py, lambda x: x["reach"]), m(c, lambda x: x["reach"])
    pC, cC = m(py, lambda x: x["cells"]), m(c, lambda x: x["cells"])
    pN, cN = statistics.median(x["nodes"] for x in py), statistics.median(x["nodes"] for x in c)
    pL, cL = m(py, lambda x: x["leaf"] / max(1, x["cells"])), m(c, lambda x: x["leaf"] / max(1, x["cells"]))
    d = [(cH - pH) / pH, (cR - pR) / pR, (cC - pC) / pC, (cN - pN) / pN, cL - pL]
    tol = [0.10, 0.20, 0.20 if giant else 0.15, 0.25 if giant else 0.20, 0.03]
    w = max(abs(a) / b for a, b in zip(d, tol))
    worst_all = max(worst_all, w)
    print(f"{name:26s} {100*d[0]:+6.1f} {100*d[1]:+6.1f} {100*d[2]:+6.1f} {100*d[3]:+10.1f}   {d[4]:+.3f}   {w:.2f}")
print(f"worst fraction of tolerance used: {worst_all:.2f}")
