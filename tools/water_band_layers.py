"""WaterCore §63 - which water layer draws each shore defect. WaterBench_Coast (8109), Release: at a pose, a still with everything as
shipped, then one still per layer switched OFF (the others as shipped), each restored after. Layers: the drawn sea swell
(water_sea_draw), the shore band (water_av_shore_follow - its band released), the record's drawn tiles (water_av_record_draw), the
ripples (water_ripples enabled), the far skin (water_av_skin). Writes <tag>_<layer>.png and a 2-column contact sheet <tag>_sheet.png.
    python tools/water_band_layers.py [--pose x,y,z,yaw,pitch] [--tag w63_layers] [--out DIR]
"""
import argparse, pathlib, subprocess, sys, time
from PIL import Image, ImageDraw
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set

HIGH = "190,48,668,90,-40"   # water_w62_clip.py's last path point (30 m over the band)
LAYERS = [("shipped", None, None, None),
          ("sea_swell_off", "water_sea_draw", {"on": False}, {"on": True}),
          ("band_off", "water_av_shore_follow", {"on": False}, {"on": True}),
          ("record_off", "water_av_record_draw", {"on": False}, {"on": True}),
          ("ripples_off", "water_ripples", {"enabled": False}, {"enabled": True}),
          ("skin_off", "water_av_skin", {"on": False}, {"on": True})]


def grab(window, path):
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-f", "gdigrab", "-i", f"title={window}", "-frames:v", "1", str(path)], check=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pose", default=HIGH)
    ap.add_argument("--tag", default="w63_layers")
    ap.add_argument("--out", default=".")
    ap.add_argument("--window", default="WaterBench_Coast")
    ap.add_argument("--settle", type=float, default=6.0)
    a = ap.parse_args()
    out = pathlib.Path(a.out); out.mkdir(parents=True, exist_ok=True)
    api = Api("http://127.0.0.1:8109"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception: pass
    x, y, z, yaw, pitch = (float(v) for v in a.pose.split(","))
    camera_set(api, {"x": x, "y": y, "z": z, "yaw": yaw, "pitch": pitch})
    time.sleep(a.settle)
    shots = []
    for name, route, off, on in LAYERS:
        if route: print(name, api.debug(route, off))
        time.sleep(a.settle)
        p = out / f"{a.tag}_{name}.png"; grab(a.window, p); shots.append((name, p))
        if route: api.debug(route, on); time.sleep(2)
    ims = [Image.open(p).convert("RGB") for _, p in shots]
    w, h = ims[0].size; sw, sh = w // 2, h // 2
    sheet = Image.new("RGB", (sw * 2, sh * ((len(ims) + 1) // 2)), "black")
    for i, ((name, _), im) in enumerate(zip(shots, ims)):
        t = im.resize((sw, sh)); ImageDraw.Draw(t).text((10, 10), name, fill=(255, 0, 0)); sheet.paste(t, ((i % 2) * sw, (i // 2) * sh))
    sheet.save(out / f"{a.tag}_sheet.png"); print("wrote", out / f"{a.tag}_sheet.png")


if __name__ == "__main__":
    main()
