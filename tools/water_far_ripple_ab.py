"""WaterCore §58.8 (item 6) - the far ripple A/B, live (WaterBench_Creek, port 8114; the 60 m record lake). A splash at the lake's
centre; the camera 8 m from it, 3 m up, looking across (inside the ripple reach); at 3 s after the splash a still of the same frame with the far ripple OFF and ON (water_ripples
{far: {on}}), and the slope view (water_render_core debug 9, tonemap curve 0: the ripple slope as grey) each way. Writes
docs/evidence/water_core_m4/far_ripple_{off,on}{,_slope}.png and far_ripple_sheet.png.
    python tools/water_far_ripple_ab.py
    python tools/water_far_ripple_ab.py --clip --tag w58_far_ripple [--gain 1]   # the OFF / ON side-by-side clip (+ <tag>.json)
"""
import pathlib, shutil, subprocess, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
import water_play_scene as P

EV = pathlib.Path(__file__).resolve().parent.parent / "docs" / "evidence" / "water_core_m4"
# within the ripple reach (a layer exists only within ~21 m of the viewer - 50 m back, layers 0: nothing to derive from); 8 m from the
# splash, looking across it - the distance fade (13 -> 21 m) in the middle of the frame, the far ripple past it
CAM = {"x": P.X0 + P.W / 2, "y": P.TOP + 3.0, "z": P.Z0 + P.W / 2 + 8.0, "yaw": -90.0, "pitch": -8.0}


def motion(ff, name, rows=(0.30, 0.55)):
    """two stills 0.3 s apart, the mean |difference| (0-255) over a band of rows - NOTE (2026-11-28): at this pose the band holds the
    splash itself, so it does not isolate the far water (OFF read 10.0, ON 8.4 on the first take); kept in the json only"""
    import numpy as np
    from PIL import Image
    ps = []
    for k in (0, 1):
        p = EV / f"{name}_m{k}.png"
        subprocess.run([ff, "-y", "-loglevel", "error", "-f", "gdigrab", "-draw_mouse", "0", "-i", "title=WaterBench_Creek", "-frames:v", "1",
                        "-vf", "crop=954:560:243:60", str(p)], check=True)
        ps.append(np.asarray(Image.open(p).convert("L")).astype(np.float32)); p.unlink(missing_ok=True)
        if k == 0: time.sleep(0.3)
    h = ps[0].shape[0]; r0, r1 = int(rows[0] * h), int(rows[1] * h)
    return round(float(np.abs(ps[1][r0:r1] - ps[0][r0:r1]).mean()), 3)


def clip(api, ff, a):
    """58.8's clip: the same splash 8 m off, far ripple OFF then ON, the camera still; side by side"""
    from water_sweep_clip import write_srt, record, caption, fps
    out = {"camera": CAM, "gain": a.gain, "takes": []}
    for on in (False, True):
        far = api.debug("water_ripples", {"far": {"on": on, "gain": a.gain}, "shape": False}).get("far")
        camera_set(api, CAM); time.sleep(1.0)
        key = "on" if on else "off"
        raw = EV / f"{a.tag}_{key}_raw.mp4"
        rec = record(ff, "WaterBench_Creek", a.seconds, raw); t0 = time.time(); fr = []; splashed = False; mv = None; bands = None
        while rec.poll() is None:
            t = time.time() - t0
            if not splashed and t >= 1.0:
                api.debug("water_av_impulse", {"x": P.X0 + P.W / 2, "y": P.TOP + 1.9, "z": P.Z0 + P.W / 2, "radius": 2.0, "strength": 8.0, "dx": 0.0, "dy": -1.0, "dz": 0.0})
                splashed = True
            if mv is None and t >= 4.0:
                mv = motion(ff, f"{a.tag}_{key}")
                bands = api.debug("water_ripples", {"shape": False}).get("far")
            fr.append(fps(api)); time.sleep(0.4)
        fl = [f for f in fr if f]
        bl = ((bands or {}).get("bands") or [[0, 0, 0]])[0]
        label = (f"FAR RIPPLE {'ON' if on else 'OFF (today)'} - a splash 8 m from the camera, inside the ripple reach; past ~13-21 m the rings"
                 f"{' hand over to the far ripple (motion carried on)' if on else ' fade to still water'}\n"
                 f"the layer's slope by wave size 0.45 / 1.8 / 7.1 m: {bl[0]:.4f} / {bl[1]:.4f} / {bl[2]:.4f}"
                 f"{' - drawn past the window' if on else ' - not drawn past it'} | {min(fl or [0]):.0f}-{max(fl or [0]):.0f} fps")
        srt = EV / f"{a.tag}_{key}.srt"
        write_srt(srt, [(0.0, label)], a.seconds)
        caption(ff, raw, srt, EV / f"{a.tag}_{key}.mp4", "954:560:243:60")
        raw.unlink(missing_ok=True)
        out["takes"].append({"on": on, "far_set": far, "far_at_4s": bands, "far_motion": mv, "fps": fr})
        print(key, "motion", mv, "bands", (bands or {}).get("bands"), flush=True)
        time.sleep(25.0)   # the patch settles before the other take
    api.debug("water_ripples", {"far": {"on": False}, "shape": False})
    subprocess.run([ff, "-y", "-loglevel", "error", "-i", f"{a.tag}_off.mp4", "-i", f"{a.tag}_on.mp4", "-filter_complex",
                    "[0:v][1:v]hstack=inputs=2[v]", "-map", "[v]", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "21",
                    f"{a.tag}_side_by_side.mp4"], check=True, cwd=str(EV))
    import json
    (EV / f"{a.tag}.json").write_text(json.dumps(out, indent=1))
    print("wrote", EV / f"{a.tag}_side_by_side.mp4")


def main():
    import argparse
    ap = argparse.ArgumentParser(); ap.add_argument("--gain", type=float, default=1.0); ap.add_argument("--tag", default="far_ripple")
    ap.add_argument("--clip", action="store_true", help="the OFF / ON clip (58.8's L4) instead of the stills"); ap.add_argument("--seconds", type=float, default=11.0)
    a = ap.parse_args()
    ff = shutil.which("ffmpeg")
    api = Api("http://127.0.0.1:8114"); api.wait_status(600)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception as e: print("editor_panels:", e)
    api.debug("water_av_realtime", {"on": True})
    camera_set(api, CAM); time.sleep(10.0)
    if a.clip: return clip(api, ff, a)

    def grab(name):
        subprocess.run([ff, "-y", "-loglevel", "error", "-f", "gdigrab", "-draw_mouse", "0", "-i", "title=WaterBench_Creek", "-frames:v", "1",
                        "-vf", "crop=954:560:243:60", str(EV / f"{name}.png")], check=True)

    for on in (False, True):
        print("far", api.debug("water_ripples", {"far": {"on": on, "gain": a.gain}}).get("far"), flush=True)
        api.debug("water_av_impulse", {"x": P.X0 + P.W / 2, "y": P.TOP + 1.9, "z": P.Z0 + P.W / 2, "radius": 2.0, "strength": 8.0, "dx": 0.0, "dy": -1.0, "dz": 0.0})
        time.sleep(3.0)
        tag = "on" if on else "off"
        grab(f"{a.tag}_{tag}")
        api.post("/api/debug/tonemap", {"curve": 0}); api.debug("water_render_core", {"debug": 9}); time.sleep(0.5)
        grab(f"{a.tag}_{tag}_slope")
        api.debug("water_render_core", {"debug": 0}); api.post("/api/debug/tonemap", {"curve": 1})
        time.sleep(25.0)   # the patch settles before the other take
    api.debug("water_ripples", {"far": {"on": False}})
    subprocess.run([ff, "-y", "-loglevel", "error"] + sum([["-i", str(EV / f"{a.tag}_{n}.png")] for n in ("off", "on", "off_slope", "on_slope")], []) +
                   ["-filter_complex", "[0][1][2][3]xstack=inputs=4:layout=0_0|w0_0|0_h0|w0_h0", str(EV / f"{a.tag}_sheet.png")], check=True)
    print("wrote", EV / f"{a.tag}_sheet.png")


if __name__ == "__main__":
    main()
