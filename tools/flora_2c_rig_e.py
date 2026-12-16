#!/usr/bin/env python3
"""Rig E, live half (docs/TreeSystemPlan.md §7.4 / §3.9, phase 2c): water plants from the PLANNED water, on Release.

Two engines, one after the other, on the SAME Perlin world (seed 7, streaming) at the same spot -- a still lake near a
river (found by FloraWater.DISABLED_TempLakeScan; the plan's "near the origin" has no such water on seeds 1..24,
measured): the FloraWaterLab project with
  phase "plants"  : world.floraGenerator "forge-v2" (the generator stamps every plant, water plants included);
  phase "control" : the same world with flora OFF (floraOverride density 0) -- "before stamping".
Each phase starts from a deleted world DB, poses the camera at the spot, waits for residency, then measures:
  1. flora_plan (the engine's own deterministic plan) near the spot: every AQUATIC placement's column is wet in the
     water the engine reads (water_query, the record), within the species' depth band, still water for lily/pondweed
     ("still"/"still_or_slow"); every LAND placement's column is dry.          [plants phase]
  2. each aquatic placement's stem cube READ BACK from the world holds plant voxels of a plant material. [plants]
  3. water_spans_stored over the rect: identical in both phases (plants never alter the planned water record).
  4. water_validate over the rect: unloaded 0, wet > 0, rim_leaks 0 -- in both phases.
PREDICTION (written before the run): all four hold; aquatic placements > 0 at the spot.
Known limit, recorded (§3.9): the record is per 1 m column; plant voxels displace water only where the water core
simulates a patch (it reads solidity from the light occupancy) -- check 3 shows the record itself is untouched.

Provenance: every plant is the engine's own forge-v2 generation (no API placement, no hand-placed voxels).
Engine: build/editor/Release/phyxel.exe --project <FloraWaterLab> --port 8471, launched and stopped by this script.
"""
import json
import os
import subprocess
import sys
import time
import urllib.request

API = "http://127.0.0.1:8471"
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
PROJ = os.path.join(os.path.expanduser("~"), "Documents", "PhyxelProjects", "FloraWaterLab")
EXE = os.path.join(REPO, "build", "editor", "Release", "phyxel.exe")
UVPY = os.path.join(os.path.expanduser("~"), "AppData", "Roaming", "uv", "python", "cpython-3.12.10-windows-x86_64-none")
PLANT_MATS = ("Reed", "CattailHead", "LilyPad", "Pondweed", "Kelp")   # the aquatic species' materials (materials.json)
TERRAIN = ("Dirt", "Grass", "GrassForest", "GrassSavanna", "SnowGrass", "Snow", "Stone", "Sand", "Gravel", "Sandstone", "Cobblestone")


def call(method, path, body=None, timeout=120):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(API + path, data=data, method=method, headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read().decode() or "{}")


def species_bands():
    """Depth bands + flow from tree_growth.json (the generator's own source; each field is {"value": ...})."""
    sp = json.load(open(os.path.join(REPO, "resources", "tree_growth.json"), encoding="utf-8"))["species"]
    val = lambda s, k: (s.get(k) or {}).get("value")
    out = {}
    for name, s in sp.items():
        if s.get("form") != "aquatic":
            continue
        lo, hi = val(s, "depth_min_m"), val(s, "depth_max_m")
        out[name] = (float(lo or 0.0), float(hi) if hi is not None else 1e9, val(s, "flow"))
    return out


def write_game(spot, flora_on):
    world = {"type": "Perlin", "seed": 7, "streaming": True, "loadRadius": 7, "unloadRadius": 10}
    if flora_on:
        world["floraGenerator"] = "forge-v2"
    else:
        world["floraOverride"] = {"spacing": 128, "density": 0.0, "template": "forge_oak_m"}
    g = {"name": "FloraWaterLab", "description": "Rig E live (docs/TreeSystemPlan.md 2c): seed 7 lake + river; "
         "written by tools/flora_2c_rig_e.py", "world": world, "water": {"enabled": True},
         "camera": {"position": {"x": spot[0], "y": spot[1] + 40, "z": spot[2] + 40}, "yaw": -90, "pitch": -40},
         "dayNight": {"enabled": True, "timeOfDay": 11.0, "dayLengthSeconds": 1200}}
    json.dump(g, open(os.path.join(PROJ, "game.json"), "w", encoding="utf-8"), indent=1)
    for f in ("default.db", "default.db-wal", "default.db-shm"):
        p = os.path.join(PROJ, "worlds", f)
        if os.path.exists(p):
            os.remove(p)


def launch():
    env = dict(os.environ)
    env["PATH"] = env.get("PATH", "") + os.pathsep + UVPY
    proc = subprocess.Popen([EXE, "--project", PROJ, "--port", "8471"], cwd=REPO, env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(240):
        time.sleep(1.0)
        if proc.poll() is not None:
            raise RuntimeError("engine exited during startup")
        try:
            call("GET", "/api/status", timeout=5)
            return proc
        except Exception:
            pass
    raise RuntimeError("engine API never came up")


def stop(proc):
    try:
        proc.terminate(); proc.wait(timeout=30)
    except Exception:
        proc.kill()


def settle(rect, spot, say):
    """Pose the camera above the spot. The surface height is not known before chunks load (the height query reads
    loaded voxels), so try candidate camera heights until the terrain under the spot is resident."""
    cands = ([spot[1] + 40] if spot[1] > 0 else []) + [140, 220, 90, 300]
    for cy in cands:
        call("POST", "/api/camera", {"position": {"x": spot[0], "y": cy, "z": spot[2] + 40}, "yaw": -90, "pitch": -40})
        for _ in range(15):
            time.sleep(2.0)
            h = call("GET", f"/api/world/terrain_height?x={int(spot[0])}&z={int(spot[2])}&max_y=400")
            if h.get("surface_y") is not None:
                call("POST", "/api/camera", {"position": {"x": spot[0], "y": h["surface_y"] + 40, "z": spot[2] + 40},
                                              "yaw": -90, "pitch": -40})
                say(f"surface under the spot: y {h['surface_y']} (camera {h['surface_y'] + 40})")
                break
        else:
            continue
        break
    for i in range(120):
        v = call("POST", "/api/debug/water_validate", {"x1": rect[0], "z1": rect[1], "x2": rect[2], "z2": rect[3], "maxY": 400}, timeout=300)
        if v.get("unloaded", 1) == 0:
            time.sleep(10.0)   # let the last chunks finish meshing / stamping
            return call("POST", "/api/debug/water_validate", {"x1": rect[0], "z1": rect[1], "x2": rect[2], "z2": rect[3], "maxY": 400}, timeout=300)
        time.sleep(2.0)
    say(f"residency never complete: {v}")
    return v


def run_phase(spot, flora_on, rect, say, bands):
    write_game(spot, flora_on)
    proc = launch()
    try:
        v = settle(rect, spot, say)
        spans = call("POST", "/api/debug/water_spans_stored", {"x1": rect[0], "z1": rect[1], "x2": rect[2], "z2": rect[3]}, timeout=300)
        res = {"validate": v, "spans": spans}
        if flora_on:
            cols = call("POST", "/api/debug/water_spans_stored", {"x1": rect[0], "z1": rect[1], "x2": rect[2], "z2": rect[3],
                                                                  "columns": True}, timeout=300).get("span_columns", [])
            tops = {}
            for x, z, top in cols:   # the RECORD per 1 m column (several spans per column: keep the highest)
                tops[(x, z)] = max(top, tops.get((x, z), -1e9))
            plan = call("POST", "/api/debug/flora_plan", {"x": spot[0], "z": spot[2], "radius": (rect[2] - rect[0]) // 2}, timeout=300)
            res["plan"] = [p for p in plan.get("trees", []) if rect[0] <= p["x"] <= rect[2] and rect[1] <= p["z"] <= rect[3]]
            res["cols"] = []
            for p in res["plan"]:
                x, z = int(p["x"]), int(p["z"])
                top = tops.get((x, z))
                # run 2 (2026-12-08): the STEM column read back voxel by voxel (voxfound_preview voxel_column, main
                # thread) -- the 1/8 m column the stamp anchors the plant on (x*8+4, z*8+4); the ground = the top
                # terrain voxel; the plant = its voxels in that column (run 1 read 1 m cubes: a ceiling estimate that
                # could not separate a planner error from its own)
                ground, plant = None, []
                y0 = int(p["y"]) - 3
                colr = call("POST", "/api/debug/voxfound_preview",
                            {"voxel_column": {"vx": x * 8 + 4, "vz": z * 8 + 4, "y0": y0, "y1": int(p["y"]) + 6}})
                vy0 = colr.get("vy0", y0 * 8)
                for i, m in enumerate(colr.get("materials", [])):
                    if m in TERRAIN:
                        ground = (vy0 + i + 1) / 8.0
                    if m in PLANT_MATS:
                        plant.append(((vy0 + i) / 8.0, m, 1))
                river = None
                if top is not None:
                    q = call("POST", "/api/debug/water_query", {"points": [[x + 0.5, top - 0.05, z + 0.5]]}).get("points", [{}])[0]
                    river = (q.get("river") or {}).get("on_river", False)
                res["cols"].append({"top": top, "ground": ground, "plant": plant, "river": river})
        return res
    finally:
        stop(proc)


def main():
    spot = tuple(float(a) for a in sys.argv[1:4])          # x, waterTopY, z
    half = int(sys.argv[4]) if len(sys.argv) > 4 else 48
    tag = sys.argv[5] if len(sys.argv) > 5 else "spot"
    rect = (int(spot[0]) - half, int(spot[2]) - half, int(spot[0]) + half, int(spot[2]) + half)
    bands = species_bands()
    log = []
    say = lambda s: (print(s, flush=True), log.append(s))
    say(f"PREDICTION: aquatic placements > 0; each aquatic column wet within its band (still where required); every "
        f"land column dry; aquatic stem cubes hold plant voxels; water_spans_stored identical plants vs control; "
        f"water_validate unloaded 0, wet > 0, rim_leaks 0 in both. Spot {spot}, rect {rect}, bands {bands}")
    ctl = run_phase(spot, False, rect, say, bands)
    say(f"control (flora off): validate {ctl['validate']}; spans {ctl['spans']}")
    pl = run_phase(spot, True, rect, say, bands)
    say(f"plants (forge-v2): validate {pl['validate']}; spans {pl['spans']}")
    aq = land = aq_ok = land_ok = vox_ok = 0
    stamped_misfit = unstamped_dry = unstamped_other = 0
    bad = []
    vi = 0
    for p, c in zip(pl["plan"], pl["cols"]):
        name = p.get("species") or p["template"]
        if name in bands:
            aq += 1
            lo, hi, flow = bands[name]
            depth = (c["top"] - c["ground"]) if c["top"] is not None and c["ground"] is not None else -1
            ok = (c["top"] is not None and max(lo, 0.125) - 0.13 <= depth <= hi + 0.13
                  and not (flow in ("still", "still_or_slow") and c["river"]))
            aq_ok += bool(ok)
            vok = bool(c["plant"])
            vox_ok += vok
            if vok and not ok:
                stamped_misfit += 1
            if not vok:
                dry = c["top"] is not None and c["ground"] is not None and c["ground"] >= c["top"]
                unstamped_dry += dry
                unstamped_other += not dry
            dryc = c["top"] is not None and c["ground"] is not None and c["ground"] >= c["top"]
            if not (ok and vok) and not (not vok and dryc):   # every failure flora owns (the dry drops are counted)
                bad.append((name, p["x"], p["y"], p["z"], "plan depth", round(p.get("water_depth", 0), 2), c))
        else:
            land += 1
            ok = c["top"] is None
            land_ok += ok
            if not ok and len(bad) < 8:
                bad.append((name, p["x"], p["y"], p["z"], "LAND IN WATER", c))
    by = {}
    for p in pl["plan"]:
        k = p.get("species") or p["template"]
        by[k] = by.get(k, 0) + 1
    say(f"plan near the spot: {len(pl['plan'])} placements {by}")
    say(f"aquatic {aq_ok}/{aq} fit their water (record), stem voxels read back {vox_ok}/{aq}; land dry {land_ok}/{land}")
    if bad:
        say(f"first failures: {bad}")
    keys = ("spans", "chunks_with_spans", "min_top", "max_top", "total_depth")
    same = all(ctl["spans"].get(k) == pl["spans"].get(k) for k in keys)
    say(f"water record plants vs control identical: {same}")
    vg = lambda v: v.get("unloaded") == 0 and v.get("wet", 0) > 0 and v.get("rim_leaks") == 0
    say(f"stamped aquatics {vox_ok}: {vox_ok - stamped_misfit} in fitting water, {stamped_misfit} NOT; planned but not "
        f"stamped: {unstamped_dry} where the generated ground is at/above the water record's top (a water-record vs "
        f"terrain disagreement, out of flora's scope -- the stamp drops them), {unstamped_other} other")
    # flora-scoped pass (decision 2026-12-03): what flora owns -- every STAMPED aquatic in fitting water, none dropped
    # for another reason, no land plant in water, the record untouched, no rim leak
    ok = (vox_ok > 0 and stamped_misfit == 0 and unstamped_other == 0 and land_ok == land and same
          and vg(ctl["validate"]) and vg(pl["validate"]))
    say("RESULT: " + ("PASS" if ok else "FAIL"))
    say("note: water_validate 'wet' counts columns with a bake level (lake field), not water over the ground")
    with open(os.path.join(REPO, "docs", "evidence", "flora", f"p2c_rig_e_live_{tag}.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(log) + "\n")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
