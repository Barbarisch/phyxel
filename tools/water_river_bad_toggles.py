"""WaterCore §62 - with the river reach IN the bad state (water_river_hunt.py caught it; the engine still running), switch one thing
off at a time for --hold s and read the reach's GPU time per tick and the frame; each restored after, a baseline read between.
Which switch brings the reach back to ~2.3 ms a tick says what loads the GPU. JSON to --out.
    python tools/water_river_bad_toggles.py --out toggles.json [--hold 8]
"""
import argparse, json, statistics as st, sys, time, pathlib
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api

SETS = {
    "all": [("gi_off", "gi", {"enabled": False}, {"enabled": True}),
            ("shadows_off", "shadow", {"near_enabled": False, "far_enabled": False}, {"near_enabled": True, "far_enabled": True}),
            ("ripples_off", "water_ripples", {"enabled": False}, {"enabled": True}),
            ("skin_off", "water_av_skin", {"on": False}, {"on": True}),
            ("max_ticks_1", "water_av_realtime", {"max_ticks": 1}, None),
            ("record_draw_off", "water_av_record_draw", {"on": False}, {"on": True})],
    # the repeat: the two that cleared it once, alternated
    "repeat": [("skin_off", "water_av_skin", {"on": False}, {"on": True}),
               ("stage_timing_on", "water_av_kernel_timing", {"on": True, "reset": True}, {"on": False}),
               ("skin_off", "water_av_skin", {"on": False}, {"on": True}),
               ("stage_timing_on", "water_av_kernel_timing", {"on": True, "reset": True}, {"on": False}),
               ("skin_off", "water_av_skin", {"on": False}, {"on": True})]}


def read(api, hold):
    api.debug("water_av_call_log", {"on": True, "reset": True})
    time.sleep(hold)
    rows = api.debug("water_av_call_log", {"since": 0}).get("rows") or []
    api.debug("water_av_call_log", {"on": False})
    et = api.get("/api/debug/engine_timing")
    per = [(c.get("device_ms") or 0) / max(1, c.get("ticks", 1)) for c in rows]
    return {"calls": len(rows), "dev_per_tick_med": round(st.median(per), 2) if per else None,
            "ticks": sorted(set(c.get("ticks") for c in rows)), "cpu": round(et.get("cpuFrameTime") or 0, 1), "gpu": round(et.get("gpu_frame_ms") or 0, 1)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--hold", type=float, default=8.0)
    ap.add_argument("--set", default="all", choices=["all", "repeat"])
    a = ap.parse_args()
    api = Api("http://127.0.0.1:8115")
    rt = api.debug("water_av_realtime", {})
    out = {"realtime_before": rt, "steps": []}
    for name, route, off, on in SETS[a.set]:
        base = read(api, a.hold)
        r = api.debug(route, off)
        if name == "max_ticks_1": on = {"max_ticks": rt.get("max_ticks", 4)}
        test = read(api, a.hold)
        api.debug(route, on)
        print(f"{name:16s} base {base}\n{'':16s} off  {test}", flush=True)
        out["steps"].append({"name": name, "base": base, "off": test, "reply": r})
        pathlib.Path(a.out).write_text(json.dumps(out, indent=1))
    out["after"] = read(api, a.hold)
    print("after", out["after"])
    pathlib.Path(a.out).write_text(json.dumps(out, indent=1))


if __name__ == "__main__":
    main()
