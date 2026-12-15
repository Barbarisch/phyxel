#!/usr/bin/env python3
"""Phase 5 live check (docs/TreeSystemPlan.md §6 phase 5: "live placement and painting"; owner stop: try the editor UI).
Release engine, port 8471, FloraGrowthLab (flora_4_rig_a.setup(): flat streaming world, fresh forge-v2 DB), one launch.

The panel's buttons cannot be pressed from a script (inject_input reaches the game's input manager, not ImGui), so:
  1. the Flora panel is opened (/api/ui/panel {"panel":"flora"}) and captured: it renders and lists the species it got
     from the engine's flora API (the species call it makes at first render);
  2. the calls its buttons make -- species, place_plant (age slider), stand_age (the brush square around a point),
     growth (mode / advance), state, preview -- go through the SAME handler (VoxFoundWorld::handleFloraApi, via the
     /api/flora routes) and are READ BACK from the world: the placed oak's voxels, the painted patch's plant voxels.
PREDICTIONS: the capture shows the panel with a species combo (not the "flora API not available" line); species lists
the table; the placed oak (40 y) draws plant voxels at its spot; painting the lab's fern patch (24..31, 0..8) to 200 y changes the
plant voxels inside it (the control: the same box read before the paint; run 1 painted an empty square -- see the
script); advance 10 y in scripted mode moves G by 10.
Provenance: plants by the engine's forge-v2 generator through the flora API; the capture is the editor's own screenshot.
"""
import json
import os
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flora_4_rig_a as A  # noqa: E402
import flora_4_stress as S  # noqa: E402

call = A.call
LOG = []


def say(s):
    print(s, flush=True)
    LOG.append(s)


def plants(x0, x1, z0, z1, gy):
    b = S.count_box(x0, x1, z0, z1, gy + 1, gy + 25)
    return sum(c for m, c in b["generated_materials"].items() if m in S.FLORA)


def main():
    tag = sys.argv[1] if len(sys.argv) > 1 else "run"
    LOG.append(__doc__.split("PREDICTIONS")[1].split("Provenance")[0])
    A.setup()
    proc = A.launch()
    S.watchdog(proc)
    S.deadline(proc, 1500)
    res = {}
    try:
        time.sleep(15)
        call("POST", "/api/flora/growth", {"mode": "scripted"})
        S.wait()
        gy = A.ground_y(16, 16)
        p = call("POST", "/api/ui/panel", {"panel": "flora", "visible": True})
        time.sleep(3.0)
        shot = call("GET", "/api/screenshot").get("path")
        if shot:
            shutil.copy(shot, os.path.join(A.REPO, "docs", "evidence", "flora", f"p5_panel_{tag}.png"))
        say(f"panel: {json.dumps(p)[:120]}; capture {shot}")
        sp = call("POST", "/api/flora/species", {})
        ids = [s["id"] for s in sp.get("species", [])]
        say(f"species: {len(ids)} -- {ids[:12]}")
        res["species listed"] = len(ids) > 5
        before = plants(14, 18, 14, 18, gy)
        r = call("POST", "/api/flora/place_plant", {"species": "oak", "age": 40, "x": 16.5, "z": 16.5, "force": True})
        S.wait()
        after = plants(14, 18, 14, 18, gy)
        say(f"place oak 40 y at (16.5, 16.5): {json.dumps(r)[:160]}; plant voxels around it {before} -> {after}")
        res["placement draws the plant"] = after > before
        # run 2: the lab's planned plants are the fern patch at (24..31, 0..8) (flora_4_rig_b step 2); run 1 painted
        # (40..55, 0..15), which holds no planned plant (plants_changed 0) -- the prediction was wrong, not the engine
        ctl = plants(24, 31, 0, 8, gy)
        s = call("POST", "/api/flora/stand_age", {"x0": 24, "z0": 0, "x1": 31, "z1": 8, "age_min": 200, "age_max": 200})
        S.wait()
        painted = plants(24, 31, 0, 8, gy)
        say(f"paint the fern patch to 200 y: {json.dumps(s)[:200]}; plant voxels {ctl} -> {painted}")
        res["painting changes the stand"] = painted != ctl
        g0 = call("POST", "/api/flora/growth", {}).get("G", 0.0)
        call("POST", "/api/flora/growth", {"advance_years": 10})
        S.wait()
        g1 = call("POST", "/api/flora/growth", {}).get("G", 0.0)
        say(f"advance 10 y: G {g0} -> {g1}")
        res["advance moves G"] = abs((g1 - g0) - 10.0) < 1e-6
        st = call("POST", "/api/flora/state", {"x": 16.5, "z": 16.5})
        pv = call("POST", "/api/flora/preview", {"species": "oak", "age": 50})
        say(f"state at the oak: {json.dumps(st)[:200]}; preview oak 50 y: {json.dumps(pv)[:200]}")
        res["state + preview answer"] = "error" not in st and "error" not in pv
        say("RESULT: " + ("PASS" if all(res.values()) else "FAIL") + " " + json.dumps(res))
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except Exception:
            proc.kill()
    with open(os.path.join(A.REPO, "docs", "evidence", "flora", f"p5_panel_{tag}.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(LOG) + "\n")
    return 0 if res and all(res.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
