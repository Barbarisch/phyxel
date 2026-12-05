"""The water demo tour (WaterCore.md §0a, the owner's goal of 2026-12-01, step 5): the water in its final state, one stop per bench, each
recorded from the editor window in Release, captioned, then joined into ONE video with a still per stop.

  1 pond   WaterBench_Creek (8114)      the recorded 2 m pond: wood dropped from 2.5 m - a splash, then the wood floats and rests
  2 lake   WaterBench_RiverCarve (8113) the generated lake: three wood blocks - a patch wakes round them; later it sleeps back
  3 river  WaterBench_RiverFallOn (8115) the generated river, the reach following the viewer: wood dropped drifts downstream
  4 sea    WaterBench_Coast (8109)      the beach, the shore band on (shipped): the swash running up the sand, no water walls

Each bench is launched by the caller (the Release editor, its world restored first) - pass --stop to record one stop.
    python tools/water_demo_tour.py --stop pond
    python tools/water_demo_tour.py --join
"""
import argparse, json, pathlib, shutil, subprocess, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
from water_seam_seen import VIEW
from water_sweep_clip import write_srt, record, require_capture_quality, STYLE
import water_edge_blend_clips as ebc

EV = pathlib.Path(__file__).resolve().parent.parent / "docs" / "evidence" / "water_demo"


def caption(ff, raw, srt, out, crop):   # water_sweep_clip's, run in THIS folder
    vf = f"crop={crop},scale=1280:-2,subtitles={srt.name}:force_style='{STYLE}'"
    subprocess.run([ff, "-y", "-loglevel", "error", "-i", raw.name, "-vf", vf, "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "21", out.name],
                   check=True, cwd=str(EV))
STOPS = {
    "pond": ("WaterBench_Creek", 8114, 16.0),
    "lake": ("WaterBench_RiverCarve", 8113, 23.0),
    "river": ("WaterBench_RiverCarve", 8115, 14.0),   # RiverFallOn's window is titled WaterBench_RiverCarve
    "sea": ("WaterBench_Coast", 8109, 12.0),
}


def drop(api, x, y, z, n=1, spread=0.7):
    for k in range(n):
        api.debug("spawn_gpu_particle", {"x": x + spread * (k % 3) - spread, "y": y, "z": z + spread * (k // 3), "material": "Wood",
                                         "scale": 1.0 / 3.0, "lifetime": 120.0, "spin": 0.0})


def park_cursor():   # the mouse out of the shot (it sat on the HUD in a take)
    subprocess.run(["powershell", "-NoProfile", "-Command", "Add-Type -AssemblyName System.Windows.Forms; [System.Windows.Forms.Cursor]::Position = New-Object System.Drawing.Point(5, 5)"])


def wait_loaded(api, pts, timeout=300.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        rows = ebc.probe(api, pts)
        if rows and all(r.get("drawn") is not None for r in rows): return round(time.time() - t0)
        time.sleep(5)
    return None


def stop_pond(api, ff, secs, cap):
    pose = {"x": 14.0, "y": 19.0, "z": 24.0, "yaw": -131.0, "pitch": -26.0}   # ~5 m from the drop, 1 m over the water
    camera_set(api, pose); print("loaded", wait_loaded(api, [[10.5, 18.5], [20.5, 10.5]]))
    api.debug("water_av_realtime", {"on": True})
    t0 = time.time(); raw = cap["raw"]; rec = record(ff, cap["window"], secs, raw)
    time.sleep(2.0)
    drop(api, 10.5, 20.5, 19.5, n=5)   # five wood blocks from 2.5 m over the water: a splash, then they float
    rec.wait()
    return {"pose": pose, "dropped": "5 wood blocks (1/3 m) from 2.5 m over the water at t = 2 s",
            "capture": require_capture_quality(ff, raw, secs)}


def stop_lake(api, ff, secs, cap):
    """two takes joined: the wake (15 s from the drop), then - once the patch has slept back into the stored lake - 8 s of it asleep"""
    pose = {"x": -2219.0, "y": 92.5, "z": -1331.0, "yaw": -135.0, "pitch": -16.0}
    camera_set(api, pose); print("loaded", wait_loaded(api, [[-2226.5, -1339.5], [-2215.5, -1345.5]]))
    api.debug("water_av_realtime", {"on": True})
    park_cursor()
    wake = EV / "lake_wake_raw.mp4"; rec = record(ff, cap["window"], 15.0, wake)
    time.sleep(2.0)
    drop(api, -2226.5, 91.5, -1339.5, n=3)   # a patch wakes round them
    t_drop = time.time(); events = []; solver_slept_after = None; seen_patch = False
    while rec.poll() is None:
        patches = [v for v in ebc.volumes(api) if v.get("is_patch")]
        n = len(patches); seen_patch = seen_patch or n > 0
        if solver_slept_after is None and seen_patch and patches and all(v.get("asleep") for v in patches):
            solver_slept_after = round(time.time() - t_drop)
        if not events or events[-1][1] != n: events.append((round(time.time() - t_drop, 1), n))
        time.sleep(1.0)
    wake_capture = require_capture_quality(ff, wake, 15.0)
    returned_after = None
    while time.time() - t_drop < 180.0:
        patches = [v for v in ebc.volumes(api) if v.get("is_patch")]
        n = len(patches); seen_patch = seen_patch or n > 0
        if solver_slept_after is None and seen_patch and patches and all(v.get("asleep") for v in patches):
            solver_slept_after = round(time.time() - t_drop)
        if not events or events[-1][1] != n: events.append((round(time.time() - t_drop, 1), n))
        if seen_patch and n == 0: returned_after = round(time.time() - t_drop); break
        time.sleep(2.0)
    time.sleep(2.0)
    park_cursor()
    asleep = EV / "lake_asleep_raw.mp4"; record(ff, cap["window"], 8.0, asleep).wait()
    asleep_capture = require_capture_quality(ff, asleep, 8.0)
    x, y, w, h = VIEW
    for raw, srt_text, out in ((wake, CAPTIONS["lake"], "lake_a.mp4"),
                               (asleep, f"2 LAKE - the patch returned to the stored lake {returned_after} s after the drop" if returned_after else
                                        (f"2 LAKE - the solver slept after {solver_slept_after} s; the ripple hand-off had NOT returned the patch by 180 s" if solver_slept_after else
                                         "2 LAKE - the patch solver had NOT slept by 180 s"), "lake_b.mp4")):
        srt = raw.with_suffix(".srt"); write_srt(srt, [(0.0, srt_text)], 15.0)
        caption(ff, raw, srt, EV / out, f"{w - w % 2}:{h - h % 2}:{x}:{y}")
        raw.unlink(missing_ok=True); srt.unlink(missing_ok=True)
    a_path, b_path = (EV / "lake_a.mp4").as_posix(), (EV / "lake_b.mp4").as_posix()
    lst = EV / "lake_list.txt"; lst.write_text(f"file '{a_path}'\nfile '{b_path}'\n")
    subprocess.run([ff, "-loglevel", "error", "-y", "-f", "concat", "-safe", "0", "-i", str(lst), "-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p",
                    str(cap["raw"])], check=True)
    for f in (lst, EV / "lake_a.mp4", EV / "lake_b.mp4"): f.unlink(missing_ok=True)
    cap["precaptioned"] = True
    return {"pose": pose, "dropped": "3 wood blocks at t = 2 s", "patches_over_time_after_drop": events,
            "solver_slept_after_s": solver_slept_after, "returned_to_record_after_s": returned_after,
            "capture": {"wake": wake_capture, "asleep": asleep_capture}}


def stop_river(api, ff, secs, cap):
    pose = {"x": -1712.0, "y": 27.0, "z": -1031.0, "yaw": -150.0, "pitch": -24.0}
    camera_set(api, pose); print("loaded", wait_loaded(api, [[-1729.5, -1040.5]]))
    api.debug("water_av_realtime", {"on": True})
    park_cursor(); raw = cap["raw"]; rec = record(ff, cap["window"], secs, raw)
    time.sleep(2.0)
    drop(api, -1726.5, 22.5, -1040.5, n=3)
    rec.wait()
    return {"pose": pose, "dropped": "3 wood blocks into the river at t = 2 s",
            "capture": require_capture_quality(ff, raw, secs)}


def stop_sea(api, ff, secs, cap):
    pose = {"x": 150.0, "y": 18.2, "z": 688.0, "yaw": 60.0, "pitch": -14.0}
    api.post("/api/debug/water_av_shore_follow", {"on": True})
    camera_set(api, pose); print("loaded", wait_loaded(api, [[150.5, 700.5]]))
    t0 = time.time()
    while time.time() - t0 < 30 and not api.post("/api/debug/water_av_shore_follow", {}).get("band_id"): time.sleep(0.5)
    time.sleep(6.0)
    park_cursor(); raw = cap["raw"]; rec = record(ff, cap["window"], secs, raw)
    rec.wait()
    return {"pose": pose, "band": api.post("/api/debug/water_av_shore_follow", {}).get("band_id"),
            "capture": require_capture_quality(ff, raw, secs)}


CAPTIONS = {
    "pond": "1 POND - the recorded 2 m pond on Creek: wood dropped in splashes, then floats and comes to rest",
    "lake": "2 LAKE - wood dropped on the generated lake: a small patch wakes round the splash, then sleeps back into the stored lake",
    "river": "3 RIVER - the generated river, its near stretch simulated: dropped wood drifts downstream with the current",
    "sea": "4 SEA - the beach on Coast, the shore band on: the swash runs up the sand and blends into the sea; no water walls",
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stop", choices=list(STOPS))
    ap.add_argument("--join", action="store_true")
    a = ap.parse_args()
    ff = shutil.which("ffmpeg")
    EV.mkdir(parents=True, exist_ok=True)
    if a.stop:
        window, port, secs = STOPS[a.stop]
        api = Api(f"http://127.0.0.1:{port}"); api.wait_status(900)
        try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
        except Exception as e: print("editor_panels:", e)
        cap = {"window": window, "raw": EV / f"{a.stop}_raw.mp4"}
        info = {"pond": stop_pond, "lake": stop_lake, "river": stop_river, "sea": stop_sea}[a.stop](api, ff, secs, cap)
        if cap.get("precaptioned"):
            cap["raw"].replace(EV / f"{a.stop}.mp4")
        else:
            srt = EV / f"{a.stop}.srt"; write_srt(srt, [(0.0, CAPTIONS[a.stop])], secs)
            x, y, w, h = VIEW
            caption(ff, cap["raw"], srt, EV / f"{a.stop}.mp4", f"{w - w % 2}:{h - h % 2}:{x}:{y}")
            cap["raw"].unlink(missing_ok=True)
        subprocess.run([ff, "-loglevel", "error", "-y", "-ss", str(min(secs - 1.0, 6.0)), "-i", str(EV / f"{a.stop}.mp4"), "-frames:v", "1",
                        str(EV / f"{a.stop}_still.png")], check=True)
        (EV / f"{a.stop}.json").write_text(json.dumps(info, indent=1))
        print(a.stop, json.dumps(info))
    if a.join:
        lst = EV / "tour_list.txt"
        lst.write_text("".join(f"file '{(EV / f'{s}.mp4').as_posix()}'\n" for s in STOPS))
        subprocess.run([ff, "-loglevel", "error", "-y", "-f", "concat", "-safe", "0", "-i", str(lst), "-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p",
                        str(EV / "water_demo_tour.mp4")], check=True)
        lst.unlink()
        print("wrote", EV / "water_demo_tour.mp4")


if __name__ == "__main__":
    main()
