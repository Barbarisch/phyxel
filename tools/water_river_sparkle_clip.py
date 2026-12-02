"""WaterCore §58 item 4 (58.5 item 1: the owner's call - the river ripple layer's white sparkle on a flowing reach: keep, tone down or
off). WaterBench_RiverCarve (port 8113), the W5.2b flight's first pose over the river (the reach follows the viewer, 54.3); three
takes back to back at the same pose: the sparkle at FULL strength (shipped, gain 1), TONED DOWN (water_ripples {river: {gain}} -
the layer's drawn slope scaled; draw only), and OFF (gain 0: its rings simulated, not drawn). One clip of the three side by side.
OFF is the gain at 0, not the layer switched off: with the river layer off the reach gets a pond ripple layer of its own (the look
before W5.3) and glints again (measured 2026-11-28: slot 0 then held by the reach's volume).

The numbers per take: the share of water-area pixels drawn near white (luminance >= 0.85 of full scale), the mean of 5 stills through
the take - the glints themselves; the DRAWN ripple slope (water_render_core debug 9, tonemap curve 0: the slope as grey, 0..1 = 0..0.5)
averaged over the water's pixels - what makes the glints; and the river layer's own state (unchanged by the gain: draw only).

    python tools/water_river_sparkle_clip.py [--tag w58_river_sparkle] [--gain 0.35] [--seconds 8]
Writes docs/evidence/water_core_m4/<tag>_{full,toned,off}.mp4, <tag>_side_by_side.mp4, <tag>.json (+ the stills).
"""
import argparse, json, pathlib, shutil, subprocess, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
from water_sweep_clip import EV, write_srt, record, caption, fps
import water_w52b_follow as F
import water_w5_river_current as w51

WINDOW = "WaterBench_RiverCarve"
CROP = "954:560:243:60"


def still(ff, name):
    p = EV / f"{name}.png"
    subprocess.run([ff, "-y", "-loglevel", "error", "-f", "gdigrab", "-draw_mouse", "0", "-i", f"title={WINDOW}", "-frames:v", "1",
                    "-vf", f"crop={CROP}", str(p)], check=True)
    return p


def bright_share(png, water_png=None):
    import numpy as np
    from PIL import Image
    a = np.asarray(Image.open(png).convert("RGB")).astype(np.float32) / 255.0
    lum = 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]
    mask = np.ones(lum.shape, bool)
    if water_png is not None:   # the water's pixels: where the normals view (debug 1 draws ONLY the water as its normal) differs from the frame
        w0 = np.asarray(Image.open(water_png[0]).convert("RGB")).astype(np.float32) / 255.0
        w1 = np.asarray(Image.open(water_png[1]).convert("RGB")).astype(np.float32) / 255.0
        mask = np.abs(w1 - w0).mean(axis=2) > 0.12
    n = int(mask.sum())
    return {"water_px": n, "bright_px": int(((lum >= 0.85) & mask).sum()),
            "bright_share": round(float(((lum >= 0.85) & mask).sum()) / max(n, 1), 5)}


def slope_mean(png, water_png):
    """the debug-9 grey (the drawn ripple slope x 2, 0..1) over the water's pixels: the mean slope drawn"""
    import numpy as np
    from PIL import Image
    g = np.asarray(Image.open(png).convert("L")).astype(np.float32) / 255.0
    w0 = np.asarray(Image.open(water_png[0]).convert("RGB")).astype(np.float32) / 255.0
    w1 = np.asarray(Image.open(water_png[1]).convert("RGB")).astype(np.float32) / 255.0
    mask = np.abs(w1 - w0).mean(axis=2) > 0.12
    return round(float(g[mask].mean()) * 0.5, 5) if mask.any() else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="http://127.0.0.1:8113")
    ap.add_argument("--tag", default="w58_river_sparkle")
    ap.add_argument("--gain", type=float, default=0.35)
    ap.add_argument("--seconds", type=float, default=8.0)
    a = ap.parse_args()
    ff = shutil.which("ffmpeg")
    api = Api(a.url); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception as e: print("editor_panels:", e)
    api.debug("water_av_realtime", {"on": True})
    fol0 = F.follow(api)
    F.follow(api, on=True)
    camera_set(api, w51.SITES["river"]["cam"]); time.sleep(12.0)
    wps = F.waypoints(F.trace(api))
    cam = wps[1]
    camera_set(api, cam); time.sleep(14.0)   # the reach made under the viewer and running (54.3)
    out = {"bench": WINDOW, "camera": cam, "gain_toned": a.gain, "follow": {k: F.follow(api).get(k) for k in ("reach_id", "makes", "min", "max")},
           "takes": []}
    # the water's pixels, once (the normals view; tonemap off so the colours are the normal's)
    api.debug("water_ripples", {"river": {"on": True, "gain": 0.0}, "shape": False}); time.sleep(0.6)
    base = still(ff, f"{a.tag}_watermask_base")
    api.post("/api/debug/tonemap", {"curve": 0}); api.debug("water_render_core", {"debug": 1}); time.sleep(0.6)
    wmask = (base, still(ff, f"{a.tag}_watermask"))
    api.debug("water_render_core", {"debug": 0}); api.post("/api/debug/tonemap", {"curve": 1}); time.sleep(0.6)
    takes = [("full", "FULL - the river ripple layer's sparkle as shipped (gain 1)", {"river": {"on": True, "gain": 1.0}}),
             ("toned", f"TONED DOWN - the river layer drawn at {a.gain:g} of its slope (draw only)", {"river": {"on": True, "gain": a.gain}}),
             ("off", "OFF - the river layer drawn at 0 (its rings simulated, not drawn)", {"river": {"on": True, "gain": 0.0}})]
    try:
        for key, label, body in takes:
            rv = api.debug("water_ripples", dict(body, shape=False)).get("river") or {}
            camera_set(api, cam); time.sleep(1.5)
            raw = EV / f"{a.tag}_{key}_raw.mp4"
            rec = record(ff, WINDOW, a.seconds, raw); t0 = time.time(); fr = []; shots = []
            while rec.poll() is None:
                fr.append(fps(api))
                if len(shots) < 5 and time.time() - t0 > 1.0 + len(shots) * (a.seconds - 2.0) / 5: shots.append(still(ff, f"{a.tag}_{key}_still{len(shots)}"))
                time.sleep(0.3)
            api.post("/api/debug/tonemap", {"curve": 0}); api.debug("water_render_core", {"debug": 9}); time.sleep(0.5)
            slope_png = still(ff, f"{a.tag}_{key}_slope")
            api.debug("water_render_core", {"debug": 0}); api.post("/api/debug/tonemap", {"curve": 1})
            ms = [bright_share(p, wmask) for p in shots]
            m = {"stills": len(ms), "water_px": ms[0]["water_px"] if ms else 0,
                 "bright_share": round(sum(x["bright_share"] for x in ms) / max(len(ms), 1), 5), "each": [x["bright_share"] for x in ms],
                 "drawn_slope_mean": slope_mean(slope_png, wmask)}
            for p in shots[1:]: p.unlink(missing_ok=True)
            srt = EV / f"{a.tag}_{key}.srt"
            fl = [f for f in fr if f]
            write_srt(srt, [(0.0, f"RIVER SPARKLE {label}\nnear-white water pixels {100 * m.get('bright_share', 0):.2f} %,"
                                  f" drawn ripple slope {m.get('drawn_slope_mean')}"
                                  f" | {min(fl or [0]):.0f}-{max(fl or [0]):.0f} fps")], a.seconds)
            caption(ff, raw, srt, EV / f"{a.tag}_{key}.mp4", CROP)
            raw.unlink(missing_ok=True)
            out["takes"].append({"take": key, "river": {k: rv.get(k) for k in ("on", "gain", "active", "wet_cells", "reach_cells")}, "pixels": m, "fps": fr})
            print(key, m, flush=True)
    finally:
        api.debug("water_ripples", {"river": {"on": True, "gain": 1.0}, "shape": False})
        if "on" in fol0: F.follow(api, on=bool(fol0["on"]))
    subprocess.run([ff, "-y", "-loglevel", "error"] + sum([["-i", f"{a.tag}_{k}.mp4"] for k, _, _ in takes], []) +
                   ["-filter_complex", "[0:v]scale=854:-2[a];[1:v]scale=854:-2[b];[2:v]scale=854:-2[c];[a][b][c]hstack=inputs=3[v]",
                    "-map", "[v]", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "21", f"{a.tag}_side_by_side.mp4"], check=True, cwd=str(EV))
    (EV / f"{a.tag}.json").write_text(json.dumps(out, indent=1))
    print("wrote", EV / f"{a.tag}_side_by_side.mp4")


if __name__ == "__main__":
    main()
