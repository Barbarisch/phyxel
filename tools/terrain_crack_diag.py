"""WaterCore §65 - the terrain cracks seen through the shore water: which candidate cause? WaterBench_Coast (8109), Release, the §63
30 m pose, every water layer OFF (record draw, skin, sea draw, shore band). Engine screenshots (/api/screenshot - a locked PC still
captures):
  A. debug view 11 (flat grey per fragment, /api/debug/shadow {"mode": 11}) with the F2.18 T-junction fix as shipped (tjunction 2,
     1/16 px), the fix OFF (tjunction 0), and the quads grown wider (1/4 px, 1 px) - a T-junction leak shrinks as the growth grows;
  B. the shaded frame (mode 0) with the shadows ON and OFF (/api/debug/shadow near/far) - shadow leaks go with the shadows.
Per capture, over the terrain area (the viewport below the horizon row): pixels BRIGHTER than their 5 x 5 median by > 40 (sky
leaking through) and DARKER by > 40 (black dots). Writes <out>/<name>.png and <out>/crack_counts.json.
    python tools/terrain_crack_diag.py --out DIR [--pose x,y,z,yaw,pitch]
"""
import argparse, json, os, pathlib, shutil, sys, time
import numpy as np
from PIL import Image, ImageFilter
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set

ROOT = pathlib.Path(__file__).resolve().parent.parent
VIEW = (242, 43, 242 + 955, 43 + 629)


def shot(api, out, name):
    r = api.get("/api/screenshot", timeout=90)
    p = r.get("path") or next((s.get("path") for s in r.get("screenshots", [])), None)
    if p and not os.path.isabs(p): p = os.path.join(ROOT, p)
    dst = out / f"{name}.png"; shutil.copy(p, dst)
    im = Image.open(dst).convert("L").crop(VIEW)
    a = np.asarray(im).astype(np.int32)
    med = np.asarray(im.filter(ImageFilter.MedianFilter(5))).astype(np.int32)
    lo = a[a.shape[0] // 3:]; mlo = med[med.shape[0] // 3:]   # the terrain below the horizon band
    bright = int(((lo - mlo) > 40).sum()); dark = int(((mlo - lo) > 40).sum())
    print(f"{name:34s} bright (sky leaks) {bright:6d}   dark (black dots) {dark:6d}", flush=True)
    return {"bright": bright, "dark": dark}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--pose", default="190,48,668,90,-40")
    ap.add_argument("--settle", type=float, default=60.0)
    a = ap.parse_args()
    out = pathlib.Path(a.out); out.mkdir(parents=True, exist_ok=True)
    api = Api("http://127.0.0.1:8109"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception: pass
    x, y, z, yaw, pitch = (float(v) for v in a.pose.split(","))
    camera_set(api, {"x": x, "y": y, "z": z, "yaw": yaw, "pitch": pitch})
    time.sleep(a.settle)
    for route, body in (("water_av_record_draw", {"on": False}), ("water_av_skin", {"on": False}), ("water_sea_draw", {"on": False}),
                        ("water_av_shore_follow", {"on": False})):
        api.debug(route, body)
    time.sleep(5)
    res = {}
    api.debug("shadow", {"mode": 11}); time.sleep(3)
    for name, tj in (("v11_tjunction_shipped_1_16px", {"tjunction": 2, "tj_px": 1.0 / 16.0}), ("v11_tjunction_off", {"tjunction": 0}),
                     ("v11_tjunction_quarter_px", {"tjunction": 2, "tj_px": 0.25}), ("v11_tjunction_1px", {"tjunction": 2, "tj_px": 1.0})):
        api.debug("voxfound_preview", tj); time.sleep(3)
        res[name] = shot(api, out, name)
    api.debug("voxfound_preview", {"tjunction": 2, "tj_px": 1.0 / 16.0})
    api.debug("shadow", {"mode": 0}); time.sleep(3)
    res["shaded_shadows_on"] = shot(api, out, "shaded_shadows_on")
    api.debug("shadow", {"near_enabled": False, "far_enabled": False}); time.sleep(4)
    res["shaded_shadows_off"] = shot(api, out, "shaded_shadows_off")
    api.debug("shadow", {"near_enabled": True, "far_enabled": True})
    (out / "crack_counts.json").write_text(json.dumps(res, indent=1))


if __name__ == "__main__":
    main()
