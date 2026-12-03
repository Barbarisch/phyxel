"""WaterCore §62 - is the river reach the GPU hog in the bad state? Assumes a fresh Release editor on WaterBench_RiverFallOn (8115).
Waits (every 2 s) for the bad state (CPU frame > 60 ms for 3 samples, up to --wait s), then: 10 s of samples as is, the reach
released (water_av_river_follow on:false) 10 s, the follow back on 20 s. Each sample: CPU / GPU frame, the reach's device ms per tick
and ticks, nvidia-smi utilisation. Prints a line per sample; JSON to --out. Exit 3 when the bad state was caught, 0 when not.
    python tools/water_river_reach_off_test.py --out reach_off.json [--wait 420]
"""
import argparse, json, pathlib, subprocess, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
import water_edge_blend_clips as ebc

POSE = {"x": -1712.0, "y": 27.0, "z": -1031.0, "yaw": -150.0, "pitch": -24.0}


def sample(api, phase, t0):
    et = api.get("/api/debug/engine_timing")
    r = next((v for v in ebc.volumes(api) if v.get("is_reach")), {})
    u = subprocess.run(["nvidia-smi", "--query-gpu=utilization.gpu", "--format=csv,noheader,nounits"], capture_output=True, text=True).stdout.strip()
    row = {"t": round(time.time() - t0, 1), "phase": phase, "cpu": round(et.get("cpuFrameTime") or 0, 1), "gpu": round(et.get("gpu_frame_ms") or 0, 1),
           "reach": r.get("id"), "ticks": r.get("gpu_ticks"), "dev_per_tick": round((r.get("gpu_device_ms") or 0) / max(1, r.get("gpu_ticks") or 1), 2),
           "ground": r.get("gpu_ground_bricks"), "awake": r.get("awake_columns"), "gpu_util": u}
    print(json.dumps(row), flush=True)
    return row


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--wait", type=float, default=420.0)
    a = ap.parse_args()
    api = Api("http://127.0.0.1:8115"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception: pass
    camera_set(api, POSE)
    rows = []; t0 = time.time(); run = 0
    while time.time() - t0 < a.wait:
        time.sleep(2)
        rows.append(sample(api, "wait", t0))
        run = run + 1 if rows[-1]["cpu"] > 60 else 0
        if run >= 3: break
    else:
        pathlib.Path(a.out).write_text(json.dumps(rows, indent=1)); print("not caught"); sys.exit(0)
    for phase, secs, action in (("bad_as_is", 10, None), ("reach_released", 10, {"on": False}), ("follow_back_on", 20, {"on": True})):
        if action is not None: print(phase, api.debug("water_av_river_follow", action).get("on"), flush=True)
        end = time.time() + secs
        while time.time() < end:
            time.sleep(2); rows.append(sample(api, phase, t0))
    pathlib.Path(a.out).write_text(json.dumps(rows, indent=1))
    sys.exit(3)


if __name__ == "__main__":
    main()
