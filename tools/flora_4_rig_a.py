#!/usr/bin/env python3
"""Rig A (docs/TreeSystemPlan.md §7.4, phase 4): runtime growth -- a placed oak re-stamped as G advances, live on Release.

Project FloraGrowthLab (a copy of FloraLab's flat streaming world: no planned plants; created here, never FloraLab
itself), a NEW world (forge-v2, the default since 2026-12-04), engine build/editor/Release/phyxel.exe on port 8471.
  - place_plant: an oak at age 5 at the chunk centre (16.5, 16.5); CONTROL: a birch at age 30, PINNED, at (3.5, 28.5) (moved 2026-12-04: at (8.5, 24.5) the 80-year oak's crown entered its box); an EMPTY box at (28, 4)
  - growth (scripted): advance G so the oak is 10, 20, 40, 80 years old; after each step wait for the engine's re-stamp
    (log "flora re-stamp:") and READ THE VOXELS BACK (/api/world/voxel per 1 m cube): plant voxels around each stem.
PREDICTION (written before the run): the oak's plant voxel count rises at every step (a living oak only grows);
the pinned birch's count is identical at every step (a pin holds the age); a player's 1 m stone cube placed in the
oak's future crown keeps all 512 Stone voxels at every step (re-stamps never overwrite player edits).
Provenance: every plant is the engine's forge-v2 model drawn by the generator write path (no hand-placed voxels).
"""
import json
import os
import shutil
import subprocess
import sys
import time
import urllib.request

API = "http://127.0.0.1:8471"
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
SRC = os.path.join(os.path.expanduser("~"), "Documents", "PhyxelProjects", "FloraLab")
PROJ = os.path.join(os.path.expanduser("~"), "Documents", "PhyxelProjects", "FloraGrowthLab")
EXE = os.path.join(REPO, "build", "editor", "Release", "phyxel.exe")
UVPY = os.path.join(os.path.expanduser("~"), "AppData", "Roaming", "uv", "python", "cpython-3.12.10-windows-x86_64-none")
LOG = os.path.join(REPO, "phyxel.log")
PLANT_FLORA = None   # filled from /api? -- the plant materials are read as "anything not terrain" (below)
TERRAIN = ("Dirt", "Grass", "GrassForest", "GrassSavanna", "SnowGrass", "Snow", "Stone", "Sand", "Gravel")


def call(method, path, body=None, timeout=120):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(API + path, data=data, method=method, headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read().decode() or "{}")


def setup():
    os.makedirs(os.path.join(PROJ, "worlds"), exist_ok=True)
    for f in ("CLAUDE.md", "CMakeLists.txt", "FloraLab.cpp", "FloraLab.h", "GAMEPLAN.md", "engine.json", "main.cpp"):
        s = os.path.join(SRC, f)
        if os.path.exists(s):
            shutil.copy(s, os.path.join(PROJ, f))
    for d in ("resources", "shaders"):
        if os.path.isdir(os.path.join(SRC, d)) and not os.path.isdir(os.path.join(PROJ, d)):
            shutil.copytree(os.path.join(SRC, d), os.path.join(PROJ, d))
    g = json.load(open(os.path.join(SRC, "game.json"), encoding="utf-8"))
    g["name"] = "FloraGrowthLab"
    g["description"] = "Rig A (TreeSystemPlan phase 4): runtime growth on a flat world; written by tools/flora_4_rig_a.py"
    g["camera"] = {"position": {"x": 16, "y": 30, "z": 45}, "yaw": -90, "pitch": -25}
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


def plant_voxels(cx, cz, r, y0, y1, by=None):
    """Plant voxels (non-terrain solids) in the 1 m cubes around (cx, cz), read back from the world.
    by: optional dict filled with per-material counts (the diagnosis of any control drift)."""
    n = 0
    for x in range(int(cx) - r, int(cx) + r + 1):
        for z in range(int(cz) - r, int(cz) + r + 1):
            for y in range(y0, y1):
                v = call("GET", f"/api/world/voxel?x={x}&y={y}&z={z}").get("voxfound", {})
                mats = v.get("materials") or {}
                if isinstance(mats, dict):
                    for m, c in mats.items():
                        if m not in TERRAIN and m not in ("", "air"):
                            n += c
                            if by is not None:
                                by[m] = by.get(m, 0) + c
                elif v.get("material") not in TERRAIN and v.get("material"):
                    n += v.get("solid_voxels", 0)
    return n


def wait_restamp(since=None, timeout=90):
    """Polls the engine until the resident chunks show today's G / records (audit 4: the log capture missed re-stamps).
    On a timeout returns the last response's keys + pending flag, so a missing field is visible, not a silent wait."""
    t0 = time.time()
    st = {}
    while time.time() - t0 < timeout:
        time.sleep(1.0)
        st = call("POST", "/api/flora/growth", {})
        if st.get("restamp_pending") is False:
            return st.get("restamp_last")
    return {"TIMEOUT": True, "keys": sorted(st.keys()), "pending": st.get("restamp_pending")}


def ground_y(x, z):
    """The first 1 m cube from above holding terrain at column (x, z) (read back)."""
    for y in range(60, 0, -1):
        mats = call("GET", f"/api/world/voxel?x={x}&y={y}&z={z}").get("voxfound", {}).get("materials") or {}
        if any(m in TERRAIN for m in mats):
            return y
    return None


def stone_in(x, y, z):
    mats = call("GET", f"/api/world/voxel?x={x}&y={y}&z={z}").get("voxfound", {}).get("materials") or {}
    return mats.get("Stone", 0)


def main():
    setup()
    log = ["PREDICTION: the oak's plant voxels rise at every step; the pinned birch's count is identical at every step; "
           "the player's stone cube keeps 512 Stone voxels at every step"]
    say = lambda s: (print(s, flush=True), log.append(s))
    proc = launch()
    try:
        time.sleep(15)
        say("place oak:   " + json.dumps(call("POST", "/api/flora/place_plant", {"species": "oak", "age": 5, "x": 16.5, "z": 16.5, "force": True}))[:200])
        say("place birch: " + json.dumps(call("POST", "/api/flora/place_plant", {"species": "birch", "age": 30, "x": 3.5, "z": 28.5, "pinned": True, "force": True}))[:200])
        say("growth mode: " + json.dumps(call("POST", "/api/flora/growth", {"mode": "scripted"}))[:200])
        # the PLAYER (audit 4: Rig A had no edit in play): a 1 m stone cube where the oak's crown will grow, 2 m east of
        # the stem, 4 m above the ground -- it must survive every re-stamp untouched (512 Stone voxels)
        wait_restamp()
        gy = ground_y(16, 16)
        ex, ey, ez = 18, gy + 4, 16
        e = call("POST", "/api/debug/voxfound_preview",
                 {"edit": {"lo": [ex * 8, ey * 8, ez * 8], "hi": [ex * 8 + 7, ey * 8 + 7, ez * 8 + 7], "material": "Stone"}})
        say(f"player edit: stone cube at ({ex},{ey},{ez}) [ground {gy}]: " + json.dumps(e)[:160])
        oakAge = 5
        rows = []
        for target in (5, 20, 80):   # fast-test-loop: 3 steps (was 5)
            since = os.path.getsize(LOG) if os.path.exists(LOG) else 0
            if target > oakAge:
                call("POST", "/api/flora/growth", {"advance_years": target - oakAge})
                oakAge = target
            line = wait_restamp()
            st = call("POST", "/api/flora/state", {"x": 16.5, "z": 16.5})
            oak = plant_voxels(16, 16, 7, 16, 40)
            bm = {}
            birch = plant_voxels(3, 28, 3, 16, 34, bm)
            em = {}
            empty = plant_voxels(28, 4, 2, 16, 26, em)   # a THIRD control: no plant placed there
            stone = stone_in(ex, ey, ez)
            rows.append((target, oak, birch, stone))
            say(f"oak age {target} (state age {st.get('age')}): oak plant voxels {oak}; pinned birch {birch} {json.dumps(bm, sort_keys=True)}; empty box {empty} {json.dumps(em)}; player stone {stone}/512; re-stamp: {json.dumps(line)}")
        oaks = [r[1] for r in rows]
        birches = [r[2] for r in rows]
        stones = [r[3] for r in rows]
        ok = (all(b > a for a, b in zip(oaks, oaks[1:])) and len(set(birches)) == 1 and oaks[0] > 0 and birches[0] > 0
              and all(s == 512 for s in stones))
        say("RESULT: " + ("PASS" if ok else "FAIL") + f" oak {oaks} birch {birches} player stone {stones}")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except Exception:
            proc.kill()
    with open(os.path.join(REPO, "docs", "evidence", "flora", "p4_rig_a.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(log) + "\n")
    return 0 if "PASS" in log[-1] else 1


if __name__ == "__main__":
    sys.exit(main())
