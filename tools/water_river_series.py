"""WaterCore §0a row 8 - does the river frame degrade over time? Release editor on WaterBench_RiverFallOn (8115), the demo's river
pose, from launch: every --every seconds for --minutes, the CPU frame (engine_timing), the water step (water_cpu_ms), and the
followed reach's GPU state (ticks, device and wait ms, bricks, awake columns, cells, mass). One row per sample; JSON out.
    python tools/water_river_series.py [--minutes 6] [--every 5] [--out river_series.json]
"""
import argparse, json, pathlib, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
import water_edge_blend_clips as ebc

POSE = {"x": -1712.0, "y": 27.0, "z": -1031.0, "yaw": -150.0, "pitch": -24.0}
KEYS = ("id", "cells", "mass", "gpu_ticks", "gpu_device_ms", "gpu_wait_ms", "gpu_host_ms", "gpu_bricks", "awake_columns",
        "moving_columns", "tall_active", "tall_columns", "tall_regrids", "gpu_pool_grows", "gpu_brick_capacity")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=6.0)
    ap.add_argument("--every", type=float, default=5.0)
    ap.add_argument("--out", default="river_series.json")
    a = ap.parse_args()
    api = Api("http://127.0.0.1:8115"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception as e: print("editor_panels:", e)
    camera_set(api, POSE)
    rows = []; t0 = time.time()
    while time.time() - t0 < a.minutes * 60:
        et = api.get("/api/debug/engine_timing")
        wc = (api.debug("water_render_core", {}).get("tiles") or {}).get("water_cpu_ms") or {}
        reach = next((v for v in ebc.volumes(api) if v.get("is_reach")), {})
        row = {"t": round(time.time() - t0, 1), "cpu": round(et.get("cpuFrameTime") or 0, 1), "gpu": round(et.get("gpu_frame_ms") or 0, 1),
               "step": round(((wc.get("in_update") or {}).get("step") or 0), 1), "ripples": round(((wc.get("in_update") or {}).get("ripples") or 0), 1),
               "reach": {k: reach.get(k) for k in KEYS}, "water": wc, "parts": et.get("detailed", {})}
        rows.append(row); print(json.dumps({k: row[k] for k in ("t", "cpu", "gpu", "step")}), flush=True)
        pathlib.Path(a.out).write_text(json.dumps(rows))
        time.sleep(a.every)


if __name__ == "__main__":
    main()
