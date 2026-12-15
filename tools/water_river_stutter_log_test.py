"""WaterCore §62.6 - does the editor's STUTTER DETECTOR keep the stall going? (Application::run logs a WARN line plus a ~2 KB profile
dump, to the console AND phyxel.log, for every frame over 30 ms - if that costs more than a frame's budget, one real hitch makes every
frame after it a "stutter" too.) Release editor on WaterBench_RiverFallOn (8115), launched fresh by the caller. Waits for the bad state
(CPU frame > 60 ms for 3 samples), then alternates 10 s phases: as shipped / the Performance log module at "error" (the detector's
lines not written) / back to "warn" / "error" again. Frames per phase (fps over the phase from engine_timing's frame counter -
water_av_host_phases frames) and the CPU frame samples. Exit 3 when caught.
    python tools/water_river_stutter_log_test.py --out stutter_log.json [--wait 600]
"""
import argparse, json, pathlib, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set

POSE = {"x": -1712.0, "y": 27.0, "z": -1031.0, "yaw": -150.0, "pitch": -24.0}


def phase(api, label, secs=10.0):
    api.debug("water_av_host_phases", {"reset": True})
    cpus = []; end = time.time() + secs
    while time.time() < end:
        time.sleep(1.0); cpus.append(round(api.get("/api/debug/engine_timing").get("cpuFrameTime") or 0, 1))
    fr = api.debug("water_av_host_phases", {}).get("frames") or 0
    row = {"phase": label, "fps": round(fr / secs, 1), "cpu_samples": cpus}
    print(json.dumps(row), flush=True)
    return row


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--wait", type=float, default=600.0)
    a = ap.parse_args()
    api = Api("http://127.0.0.1:8115"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception: pass
    camera_set(api, POSE)
    t0 = time.time(); run = 0
    while time.time() - t0 < a.wait:
        time.sleep(2)
        c = api.get("/api/debug/engine_timing").get("cpuFrameTime") or 0
        run = run + 1 if c > 60 else 0
        if run >= 3: break
    else:
        print("not caught"); sys.exit(0)
    print("caught at", round(time.time() - t0), "s", flush=True)
    rows = []
    for label, level in (("as shipped", None), ("Performance log = error", "error"), ("back to warn", "warn"),
                         ("Performance log = error", "error"), ("back to warn", "warn")):
        if level: print(api.post("/api/logs/level", {"module": "Performance", "level": level}), flush=True)
        rows.append(phase(api, label))
    pathlib.Path(a.out).write_text(json.dumps(rows, indent=1))
    sys.exit(3)


if __name__ == "__main__":
    main()
