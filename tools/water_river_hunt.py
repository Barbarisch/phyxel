"""WaterCore §62 - catch the river's intermittent ~7 fps state. Assumes a fresh Release editor on WaterBench_RiverFallOn (8115) at
launch (the caller relaunches between runs). Every --every s for --minutes: the CPU frame, the GPU passes (gpu_scopes), the water's
host phases over the interval (water_av_host_phases, reset each sample), the reach's state. When the CPU frame is over --bad-ms for
--hold samples in a row: the BAD dump - 10 s of the water call log (ticks, device ms, dispatches per call), the GPU passes, the host
phases, the reach's full record, a screenshot - written to <out>_bad.json / .png; exit code 3. Otherwise exit 0. Rows to <out>.json.
    python tools/water_river_hunt.py --out run1 [--minutes 7] [--every 2] [--bad-ms 60] [--hold 3]
"""
import argparse, json, pathlib, subprocess, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
import water_edge_blend_clips as ebc

POSE = {"x": -1712.0, "y": 27.0, "z": -1031.0, "yaw": -150.0, "pitch": -24.0}
RKEYS = ("cells", "mass", "gpu_ticks", "gpu_device_ms", "gpu_wait_ms", "gpu_host_ms", "gpu_bricks", "gpu_ground_bricks", "awake_columns",
         "gpu_dispatches", "gpu_reduce_slots", "gpu_upload_ms", "gpu_uploads", "rbgs_residual", "gpu_pool_grows", "gpu_wake_all")


def scopes(api):
    try: return {s["name"]: round(s["ms"], 3) for s in api.get("/api/debug/gpu_scopes").get("scopes", []) if s["ms"] >= 0.05}
    except Exception as e: return {"error": str(e)}


def phases(api):
    r = api.debug("water_av_host_phases", {})
    api.debug("water_av_host_phases", {"reset": True})
    return {k: round(v["ms_per_frame"], 3) for k, v in (r.get("phases") or {}).items() if v.get("ms_per_frame", 0) >= 0.1}, r.get("frames")


def profile(api):
    """the last frame's main-thread tree (frame_profile), flattened to the parts >= 0.5 ms"""
    out = {}
    def walk(n, path):
        for c in n.get("children", []) or []:
            k = path + "/" + c.get("name", "?")
            if (c.get("durationMs") or 0) >= 0.5: out[k] = round(c["durationMs"], 2)
            walk(c, k)
    try: walk(api.get("/api/debug/frame_profile").get("profile") or {}, "")
    except Exception as e: out["error"] = str(e)
    return out


def gpu_others():
    """62.4: the GPU's utilisation and every OTHER process on it (a game sharing the GPU voids the numbers)"""
    try:
        u = subprocess.run(["nvidia-smi", "--query-gpu=utilization.gpu,clocks.sm", "--format=csv,noheader,nounits"], capture_output=True, text=True, timeout=10).stdout.strip()
        apps = subprocess.run(["nvidia-smi"], capture_output=True, text=True, timeout=10).stdout
        heavy = [l.split()[-3].split("\\")[-1] for l in apps.splitlines() if ("C+G" in l or " C " in l) and any(g in l.lower() for g in ("game", "wow", ".exe")) and "phyxel" not in l.lower()]
        desk = {"explorer.exe", "lockapp.exe", "firefox.exe", "signal.exe", "crossdeviceresume.exe", "startmenuexperiencehost.exe", "searchhost.exe",
                "shellexperiencehost.exe", "msedgewebview2.exe", "logioptionsmgr.exe", "chrome.exe", "logioverlay.exe", "applicationframehost.exe",
                "textinputhost.exe", "discord.exe", "windowsterminal.exe", "phoneexperiencehost.exe", "steamwebhelper.exe", "shellhost.exe",
                "ring.exe", "systemsettings.exe"}
        return {"util_clock": u, "procs": sorted({h for h in heavy if h.lower() not in desk and not h.startswith("...")})}
    except Exception as e: return {"error": str(e)}


def window_state():
    """62.5: the foreground window's title and whether the engine window is minimised / visible (a covered window may throttle the queue)"""
    try:
        import ctypes
        u = ctypes.windll.user32
        fg = u.GetForegroundWindow(); buf = ctypes.create_unicode_buffer(256); u.GetWindowTextW(fg, buf, 256)
        eng = u.FindWindowW(None, "WaterBench_RiverCarve")
        return {"fg": buf.value[:40], "engine_fg": bool(eng) and eng == fg, "engine_iconic": bool(u.IsIconic(eng)) if eng else None}
    except Exception as e: return {"error": str(e)}


def load(api):
    try:
        d = api.get("/api/debug/load_state")
        return {"far_pending": (d.get("far_terrain") or {}).get("tiles_pending"), "far_resident": (d.get("far_terrain") or {}).get("tiles_resident"),
                **{k: v for k, v in (d.get("chunks") or {}).items() if v}, "trees_pending": (d.get("tree_meshes") or {}).get("species_builds_pending")}
    except Exception as e: return {"error": str(e)}


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")   # window titles carry any character
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--minutes", type=float, default=7.0)
    ap.add_argument("--every", type=float, default=2.0)
    ap.add_argument("--bad-ms", type=float, default=60.0)
    ap.add_argument("--hold", type=int, default=3)
    ap.add_argument("--follow-off", action="store_true", help="the control: no river reach (water_av_river_follow on:false)")
    ap.add_argument("--no-stage", action="store_true", help="skip the per-stage timing on capture (it may clear the state)")
    a = ap.parse_args()
    api = Api("http://127.0.0.1:8115"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception: pass
    if a.follow_off: print("follow off:", api.debug("water_av_river_follow", {"on": False}).get("on"))
    camera_set(api, POSE)
    api.debug("water_av_host_phases", {"reset": True})
    rows = []; t0 = time.time(); run = 0
    while time.time() - t0 < a.minutes * 60:
        time.sleep(a.every)
        et = api.get("/api/debug/engine_timing")
        ph, frames = phases(api)
        reach = next((v for v in ebc.volumes(api) if v.get("is_reach")), {})
        row = {"t": round(time.time() - t0, 1), "cpu": round(et.get("cpuFrameTime") or 0, 1), "gpu": round(et.get("gpu_frame_ms") or 0, 1),
               "frames": frames, "scopes": scopes(api), "phases": ph, "reach": {k: reach.get(k) for k in RKEYS},
               "profile": profile(api), "load": load(api), "gpu_state": gpu_others(), "window": window_state()}
        rows.append(row)
        print(row["t"], "cpu", row["cpu"], "gpu", row["gpu"], "awake", row["reach"].get("awake_columns"), "ground", row["reach"].get("gpu_ground_bricks"),
              "ticks", row["reach"].get("gpu_ticks"), "dev", row["reach"].get("gpu_device_ms"), "load", row["load"],
              "gpu%", row["gpu_state"].get("util_clock"), "win", row["window"], "top", sorted(((v, k) for k, v in row["profile"].items() if isinstance(v, float) and k.count("/") >= 2), reverse=True)[:3], flush=True)
        pathlib.Path(a.out + ".json").write_text(json.dumps(rows))
        run = run + 1 if row["cpu"] > a.bad_ms else 0
        if run >= a.hold:
            api.debug("water_av_call_log", {"on": True, "reset": True})
            time.sleep(10)
            calls = (api.debug("water_av_call_log", {"since": 0}).get("rows") or [])[-200:]
            api.debug("water_av_call_log", {"on": False})
            ph2, fr2 = phases(api)
            # then the per-stage GPU time for 10 s (the stage timestamps on - may itself change the state: recorded)
            stage_calls = []
            if not a.no_stage:
                api.debug("water_av_kernel_timing", {"on": True, "reset": True}); api.debug("water_av_call_log", {"on": True, "reset": True})
                time.sleep(10)
                stage_calls = (api.debug("water_av_call_log", {"since": 0}).get("rows") or [])[-200:]
                api.debug("water_av_kernel_timing", {"on": False}); api.debug("water_av_call_log", {"on": False})
            bad = {"row": row, "calls": calls, "stage_calls": stage_calls, "scopes": scopes(api), "phases": ph2, "frames": fr2,
                   "reach": next((v for v in ebc.volumes(api) if v.get("is_reach")), {}),
                   "follow": api.debug("water_av_river_follow", {}), "timing": api.get("/api/debug/engine_timing")}
            pathlib.Path(a.out + "_bad.json").write_text(json.dumps(bad, indent=1))
            try: subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-f", "gdigrab", "-i", "title=WaterBench_RiverCarve", "-frames:v", "1", a.out + "_bad.png"], check=True)
            except Exception as e: print("screenshot:", e)
            print("BAD caught at", row["t"], "s"); sys.exit(3)
    sys.exit(0)


if __name__ == "__main__":
    main()
