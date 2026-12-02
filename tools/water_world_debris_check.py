"""WaterCore 58.6 follow-up - loose pieces belong to their world on EVERY world change, not only a scene's (the owner, 2026-11-28:
"loose pieces are part of a specific scene ... they should stay part of their scene"). Live, engine on WaterBench_Small (port 8111),
WaterBench_Dry the other project. Each leg a prediction, checked:

  A. project switch: 2 wood + 1 stone dropped in Small's pond and settled -> projects_open Dry: 0 pieces there; -> projects_open
     Small: the same 3, each within TOL of its pose before leaving.
  B. the editor scene (File > Open a .voxel, then File > Open Project back - the menu's own deferred opens): in the editor scene 0;
     back in Small the same 3 within TOL (before: removed and lost).
  C. a definition load, in Dry: 3 pieces settled on its floor. CONTROL - a load that regenerates ANOTHER chunk (5,0,5): the 3 stay,
     within TOL. Then a load that regenerates THEIR chunk (3,0,0, the identical Flat terrain): 0 left (that terrain was replaced).

    python tools/water_world_debris_check.py [--red] [--out docs/evidence/...json]

--red sets water_coupling test_debris_world_off (the behaviour before the fix). Back up and restore BOTH projects' worlds around a run
(leg C regenerates a Dry chunk; the switches write the debris record into the world left). Dry's regenerated chunk is the same Flat
terrain, so no piece is ever inside new solid ground (nothing can be pushed up).
"""
import argparse
import json
import math
import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from water_bench import Api, camera_set  # noqa: E402

PROJECTS = Path(os.environ.get("USERPROFILE", os.path.expanduser("~"))) / "Documents" / "PhyxelProjects"
SMALL, DRY = str(PROJECTS / "WaterBench_Small"), str(PROJECTS / "WaterBench_Dry")
POND_CAM = {"x": 102.0, "y": 20.5, "z": 19.0, "yaw": -90.0, "pitch": -32.0}
DRY_CAM = {"x": 108.0, "y": 21.0, "z": 18.0, "yaw": -90.0, "pitch": -30.0}
TEMPLATE = str(Path(__file__).resolve().parent.parent / "resources" / "templates" / "test")
TOL = 0.01
checks = []


def check(name, cond, got):
    checks.append({"check": name, "ok": bool(cond), "got": got})
    print(("PASS " if cond else "FAIL ") + f"{name}: {got}")


def wait_restored(api, max_s=40.0):
    """a world's own pieces go back into the solver once their ground and water are loaded (58.6 follow-up: debris_scene.entered.waiting)"""
    t0 = time.time()
    while time.time() - t0 < max_s:
        e = ((api.debug("water_coupling").get("debris_scene") or {}).get("entered") or {})
        if not e.get("waiting"): return e
        time.sleep(0.25)
    return e


def bodies(api):
    r = api.debug("gpu_bodies")
    if not r.get("success"): raise SystemExit(f"gpu_bodies: {r}")
    return r["bodies"]


def worst_move(before, after):
    if len(after) != len(before): return float("inf")
    worst, used = 0.0, set()
    for b in before:
        best, bi = None, None
        for i, c in enumerate(after):
            if i in used or c["material"] != b["material"]: continue
            d = math.dist(b["pos"], c["pos"])
            if best is None or d < best: best, bi = d, i
        if bi is None: return float("inf")
        used.add(bi); worst = max(worst, best)
    return worst


def project_dir(api):
    try: return (api.get("/api/project/info") or {}).get("dir") or (api.get("/api/project/info") or {}).get("project_dir")
    except Exception: return None


def open_project(api, path):
    r = api.post("/api/projects/open", {"path": path}, timeout=180)
    if r.get("error") and "timed out" not in str(r.get("error")): raise SystemExit(f"projects_open {path}: {r}")
    # the route waits 5 s for the frame; a longer open still completes - wait for the project to be the one asked for
    want = Path(path).name
    t0 = time.time()
    while time.time() - t0 < 120:
        try:
            info = json.dumps(api.get("/api/project/info"))
            if want in info: break
        except Exception: pass
        time.sleep(0.5)
    time.sleep(3.0)
    wait_restored(api)


def drop(api, pts):
    api.debug("clear_dynamics"); time.sleep(0.5)
    for (x, y, z, m) in pts:
        api.debug("spawn_gpu_particle", {"x": x, "y": y, "z": z, "material": m, "scale": 1 / 3, "lifetime": 600.0, "spin": 0.0})
    time.sleep(8.0)
    api.debug("gpu_physics", {"frozen": True})   # held still until the read-back (the drift is not what is checked: water_scene_debris_check)
    return bodies(api)


def load_def(api, world):
    r = api.post("/api/game/load_definition", {"name": "debris_check", "world": world})
    aid = r.get("async_id"); res = r
    for _ in range(240):
        if aid is None: break
        res = api.get(f"/api/async/{aid}")
        if res.get("status") not in ("pending", "running", "accepted", "processing", "queued"): break
        time.sleep(0.5)
    time.sleep(2.0)
    return res.get("result") or res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="http://127.0.0.1:8111")
    ap.add_argument("--red", action="store_true")
    ap.add_argument("--template", default="")
    ap.add_argument("--out")
    a = ap.parse_args()
    api = Api(a.url); api.wait_status(600)
    print("red (test_debris_world_off):", api.debug("water_coupling", {"test_debris_world_off": a.red}).get("test_debris_world_off"))
    log = {}
    tmpl = a.template
    if not tmpl:
        cands = sorted(Path(TEMPLATE).glob("*.voxel")) or sorted((Path(TEMPLATE).parent).rglob("*.voxel"))
        tmpl = str(cands[0])
    log["template"] = tmpl

    # A. project switch (start in Small, nothing live)
    api.debug("clear_dynamics"); time.sleep(0.5)
    open_project(api, SMALL)
    camera_set(api, POND_CAM)
    before = drop(api, [(101.2, 19.5, 13.2, "Wood"), (102.8, 19.5, 14.0, "Wood"), (102.0, 21.5, 13.6, "Stone")])
    check("A dropped 3 in Small's pond", len(before) == 3, len(before))
    open_project(api, DRY); camera_set(api, DRY_CAM)
    in_dry = bodies(api); log["A_left"] = api.debug("water_coupling").get("debris_scene")
    check("A none in Dry", len(in_dry) == 0, len(in_dry))
    open_project(api, SMALL); camera_set(api, POND_CAM)
    back = bodies(api); w = worst_move(before, back); log["A_entered"] = api.debug("water_coupling").get("debris_scene")
    check("A the same 3 back in Small", len(back) == 3 and w <= TOL, {"back": len(back), "worst_m": w})
    api.debug("gpu_physics", {"frozen": False})

    # B. the editor scene and back (the File menu's own deferred opens)
    api.debug("gpu_physics", {"frozen": True})
    before_b = bodies(api) if len(back) == 3 else drop(api, [(101.2, 19.5, 13.2, "Wood"), (102.8, 19.5, 14.0, "Wood"), (102.0, 21.5, 13.6, "Stone")])
    api.debug("water_coupling", {"test_open_file": tmpl}); time.sleep(6.0)
    in_ed = bodies(api); log["B_left"] = api.debug("water_coupling").get("debris_scene")
    check("B none in the editor scene", len(in_ed) == 0, len(in_ed))
    api.debug("water_coupling", {"test_open_project": SMALL}); time.sleep(8.0); camera_set(api, POND_CAM); wait_restored(api)
    back_b = bodies(api); wb = worst_move(before_b, back_b); log["B_entered"] = api.debug("water_coupling").get("debris_scene")
    check("B the same 3 back in Small", len(back_b) == 3 and wb <= TOL, {"back": len(back_b), "worst_m": wb})
    api.debug("gpu_physics", {"frozen": False})

    # C. definition loads, in Dry
    api.debug("clear_dynamics"); time.sleep(0.5)
    open_project(api, DRY); camera_set(api, DRY_CAM)
    before_c = drop(api, [(104.2, 18.0, 10.2, "Wood"), (105.8, 18.0, 11.0, "Wood"), (105.0, 18.5, 12.6, "Stone")])
    check("C dropped 3 on Dry's floor", len(before_c) == 3, len(before_c))
    other = load_def(api, {"type": "Flat", "seed": 1, "regenerate": True, "from": {"x": 5, "y": 0, "z": 5}, "to": {"x": 5, "y": 0, "z": 5}})
    camera_set(api, DRY_CAM)
    after_other = bodies(api); wc = worst_move(before_c, after_other)
    log["C_other"] = {"load": {k: other.get(k) for k in ("success", "chunks_generated", "error")}, "debris": api.debug("water_coupling").get("debris_scene")}
    check("C CONTROL another chunk regenerated: the 3 stay", len(after_other) == 3 and wc <= TOL, {"left": len(after_other), "worst_m": wc,
                                                                                                    "chunks_generated": other.get("chunks_generated")})
    theirs = load_def(api, {"type": "Flat", "seed": 1, "regenerate": True, "from": {"x": 3, "y": 0, "z": 0}, "to": {"x": 3, "y": 0, "z": 0}})
    camera_set(api, DRY_CAM)
    after_theirs = bodies(api)
    log["C_theirs"] = {"load": {k: theirs.get(k) for k in ("success", "chunks_generated", "error")}, "debris": api.debug("water_coupling").get("debris_scene")}
    check("C their chunk regenerated: 0 left", len(after_theirs) == 0, {"left": len(after_theirs), "chunks_generated": theirs.get("chunks_generated")})

    api.debug("gpu_physics", {"frozen": False})
    api.debug("clear_dynamics")
    api.debug("water_coupling", {"test_debris_world_off": False})
    ok = all(c["ok"] for c in checks)
    print("ALL PASS" if ok else "SOME FAIL")
    if a.out: Path(a.out).write_text(json.dumps({"red": a.red, "tol_m": TOL, "checks": checks, "log": log}, indent=1), encoding="utf-8")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
