"""58.17: the whole-frame cost of the two looks now ON by default (far ripple + edge blend) vs both OFF, interleaved blocks at one pose,
after the seam tool's own setup (so the live volume the blend reads exists). Prints medians and writes JSON."""
import sys, json, time, statistics, argparse
import pathlib; sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import water_edge_blend_clips as ebc
from water_bench import Api, camera_set, camera_get

ap = argparse.ArgumentParser()
ap.add_argument("--seam", required=True, choices=["patch", "reach"])
ap.add_argument("--pose", required=True)
ap.add_argument("--blocks", type=int, default=6)
ap.add_argument("--samples", type=int, default=12)
ap.add_argument("--out", required=True)
a = ap.parse_args()
window, port = ebc.BENCH[a.seam]
api = Api(f"http://127.0.0.1:{port}"); api.wait_status(900)
try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
except Exception as e: print("editor_panels:", e)
setup = {"patch": ebc.setup_patch, "reach": ebc.setup_reach}[a.seam]
setup(api)
p = [float(v) for v in a.pose.split(",")]
camera_set(api, {"x": p[0], "y": p[1], "z": p[2], "yaw": p[3], "pitch": p[4]}); time.sleep(3.0)

def setlook(on):
    r = api.debug("water_ripples", {"far": {"on": on}, "edge_blend": {"on": on}, "shape": False})
    return r.get("far", {}).get("on"), r.get("edge_blend", {}).get("on"), r.get("edge_blend", {}).get("profiles")

rows = {True: [], False: []}
echo = {}
for b in range(a.blocks):
    for on in ((True, False) if b % 2 == 0 else (False, True)):
        echo[on] = setlook(on); time.sleep(1.0)
        for s in range(a.samples):
            et = api.get("/api/debug/engine_timing")
            rows[on].append({"cpu": et.get("cpuFrameTime"), "gpu": et.get("gpu_frame_ms")})
            time.sleep(0.15)
setlook(True)   # leave the shipped default
def med(on, k):
    v = [r[k] for r in rows[on] if r[k] is not None]
    return round(statistics.median(v), 3) if v else None
out = {"seam": a.seam, "pose": p, "echo_on": echo[True], "echo_off": echo[False], "n": {str(k): len(v) for k, v in rows.items()},
       "on": {"cpu_ms": med(True, "cpu"), "gpu_ms": med(True, "gpu")}, "off": {"cpu_ms": med(False, "cpu"), "gpu_ms": med(False, "gpu")},
       "cam": camera_get(api)}
json.dump({**out, "rows": {str(k): v for k, v in rows.items()}}, open(a.out, "w"), indent=1)
print(json.dumps(out))
