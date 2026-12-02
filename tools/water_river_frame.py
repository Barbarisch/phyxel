"""WaterCore §0a row 8 - the river's frame rate (the owner, 2026-12-01: "still has the shitty shitty fps"). Release editor on
WaterBench_RiverFallOn (8115), the demo tour's river pose, the reach following the viewer (shipped). Samples every 0.1 s for --seconds:
the whole frame (engine_timing: cpuFrameTime and its parts, gpu_frame_ms), the water's CPU parts (water_render_core water_cpu_ms),
and the reach's GPU solver time. Prints medians and, for the frames over 2 x the median, which part grew. Writes JSON.
    python tools/water_river_frame.py [--seconds 30] [--out river_frame.json]
"""
import argparse, json, pathlib, statistics, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
import water_edge_blend_clips as ebc

POSE = {"x": -1712.0, "y": 27.0, "z": -1031.0, "yaw": -150.0, "pitch": -24.0}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=30.0)
    ap.add_argument("--out", default="river_frame.json")
    ap.add_argument("--settle", type=float, default=10.0)
    ap.add_argument("--poll-volumes", action="store_true")
    a = ap.parse_args()
    api = Api("http://127.0.0.1:8115"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception as e: print("editor_panels:", e)
    camera_set(api, POSE)
    t0 = time.time()
    while time.time() - t0 < 300 and not any(r.get("drawn") is not None for r in ebc.probe(api, [[-1729.5, -1040.5]])): time.sleep(5)
    time.sleep(a.settle)
    rows = []
    t0 = time.time()
    while time.time() - t0 < a.seconds:
        et = api.get("/api/debug/engine_timing")
        wc = (api.debug("water_render_core", {}).get("tiles") or {}).get("water_cpu_ms") or {}
        vols = ebc.volumes(api) if a.poll_volumes else []   # polling the volume list adds frame cost (D9) - off by default
        reach = next((v for v in vols if v.get("is_reach")), {})
        rows.append({"t": round(time.time() - t0, 2), "cpu": et.get("cpuFrameTime"), "gpu": et.get("gpu_frame_ms"), "fps": et.get("fps"),
                     "parts": et.get("detailed", {}), "water": wc, "reach_gpu_ms": reach.get("gpu_device_ms"), "volumes": len(vols)})
        time.sleep(0.1)
    cpu = [r["cpu"] for r in rows if r["cpu"]]
    med = statistics.median(cpu)
    def mpart(get):
        v = [get(r) for r in rows if isinstance(get(r), (int, float))]
        return round(statistics.median(v), 3) if v else None
    summary = {"samples": len(rows), "cpu_frame_ms_median": round(med, 2), "cpu_frame_ms_p90": round(sorted(cpu)[int(0.9 * len(cpu))], 2),
               "cpu_frame_ms_max": round(max(cpu), 2), "gpu_frame_ms_median": mpart(lambda r: r["gpu"]),
               "water_cpu_total_median": mpart(lambda r: r["water"].get("total")), "reach_gpu_ms_median": mpart(lambda r: r["reach_gpu_ms"]),
               "parts_median": {k: mpart(lambda r, k=k: r["parts"].get(k)) for k in (rows[0]["parts"] or {})},
               "water_parts_median": {k: mpart(lambda r, k=k: r["water"].get(k)) for k in (rows[0]["water"] or {})}}
    spikes = [r for r in rows if r["cpu"] and r["cpu"] > 2 * med]
    grew = {}
    for r in spikes:
        for k, v in list((r["parts"] or {}).items()) + [("water." + k, v) for k, v in (r["water"] or {}).items()]:
            base = summary["parts_median"].get(k) if not k.startswith("water.") else summary["water_parts_median"].get(k[6:])
            if isinstance(v, (int, float)) and base is not None: grew[k] = max(grew.get(k, 0.0), v - base)
    summary["spikes"] = len(spikes)
    summary["spike_growth_ms_top"] = sorted(((round(v, 2), k) for k, v in grew.items()), reverse=True)[:6]
    pathlib.Path(a.out).write_text(json.dumps({"summary": summary, "rows": rows}, indent=1))
    print(json.dumps(summary, indent=1))


if __name__ == "__main__":
    main()
