"""WaterCore 58.6 - loose pieces belong to their scene (the owner, 2026-11-28). Live on WaterBench_Scenes (port 8112):
wood + a stone dropped in 'pond' and left to settle, their poses read (gpu_bodies); to 'dry': 0 pieces there; back to 'pond':
the same pieces, each within TOL of its pose before leaving.

    python tools/water_scene_debris_check.py [--url http://127.0.0.1:8112] [--out docs/evidence/...json]

RED before the fix (sweep_a2i_scenes_v3.json): 3 GPU bodies live in 'dry', and back in 'pond' at the dry floor's height.
"""
import argparse
import json
import math
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from water_bench import Api, camera_set  # noqa: E402

POND_CAM = {"x": 102.0, "y": 20.5, "z": 19.0, "yaw": -90.0, "pitch": -32.0}
TOL = 0.01   # metres: a piece comes back where it was (it may settle a hair once the solver runs again)


def scene(api, sid):
    r = api.post("/api/scene/transition", {"scene_id": sid})
    if not r.get("success"): raise SystemExit(f"transition {sid}: {r}")
    t0 = time.time()
    while time.time() - t0 < 60:
        s = api.get("/api/scene/active")
        if s.get("id") == sid and not s.get("transitioning", False): break
        time.sleep(0.1)
    camera_set(api, POND_CAM)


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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="http://127.0.0.1:8112")
    ap.add_argument("--out")
    a = ap.parse_args()
    api = Api(a.url); api.wait_status(600)
    if api.get("/api/scene/active").get("id") != "pond": scene(api, "pond")
    camera_set(api, POND_CAM)
    api.debug("clear_dynamics"); time.sleep(0.5)
    for (x, z) in [(101.2, 13.2), (102.8, 14.0)]:
        api.debug("spawn_gpu_particle", {"x": x, "y": 19.5, "z": z, "material": "Wood", "scale": 1 / 3, "lifetime": 600.0, "spin": 0.0})
    api.debug("spawn_gpu_particle", {"x": 102.0, "y": 21.5, "z": 13.6, "material": "Stone", "scale": 1 / 3, "lifetime": 600.0, "spin": 0.0})
    time.sleep(8.0)
    # the debris solver held still from here to the read-back: the floating wood drifts a few cm/s, so without it "where it was left"
    # would include the drift between this read and the leave, and after the restore (the fix is the record, not the drift)
    api.debug("gpu_physics", {"frozen": True})
    before = bodies(api)
    scene(api, "dry"); time.sleep(2.0)
    in_dry = bodies(api)
    left = (api.debug("water_coupling").get("debris_scene") or {})
    time.sleep(3.0)
    scene(api, "pond")
    wait_restored(api)
    back = bodies(api)
    api.debug("gpu_physics", {"frozen": False})
    entered = (api.debug("water_coupling").get("debris_scene") or {})
    checks = {"dropped": len(before) == 3, "none_in_dry": len(in_dry) == 0, "all_back": len(back) == len(before)}
    worst = 0.0
    used = set()
    for b in before:   # each piece matched to the nearest returned piece of the same material
        best, bi = None, None
        for i, c in enumerate(back):
            if i in used or c["material"] != b["material"]: continue
            d = math.dist(b["pos"], c["pos"])
            if best is None or d < best: best, bi = d, i
        if bi is None: worst = float("inf"); continue
        used.add(bi); worst = max(worst, best)
    checks["same_place"] = worst <= TOL
    out = {"checks": checks, "worst_move_m": worst, "tol_m": TOL, "before": before, "in_dry": in_dry, "back": back,
           "left": left, "entered": entered}
    print(json.dumps({"checks": checks, "worst_move_m": worst, "in_dry": len(in_dry), "before": len(before), "back": len(back),
                      "debris_scene": entered}, indent=1))
    if a.out: Path(a.out).write_text(json.dumps(out, indent=1), encoding="utf-8")
    sys.exit(0 if all(checks.values()) else 1)


if __name__ == "__main__":
    main()
