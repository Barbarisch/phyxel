"""WaterCore §64.1 - the far skin's colour across the near-water hand-over (~48 m), seen. WaterBench_Coast (8109), Release, the §63
30 m pose. Engine screenshots (/api/screenshot - rendered by the engine itself, so a locked PC still captures) with the skin ON and OFF
at the same pose; the frame's mean colour in bands of image rows (near -> far), and the step in colour where the skin begins.
    python tools/water_skin_seam_shot.py --tag w64_skin [--pose x,y,z,yaw,pitch]
Writes docs/evidence/water_core_m4/<tag>_on.png / _off.png / .json.
"""
import argparse, json, os, pathlib, shutil, sys, time
import numpy as np
from PIL import Image
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set

ROOT = pathlib.Path(__file__).resolve().parent.parent
EV = ROOT / "docs" / "evidence" / "water_core_m4"


def shot(api, dst):
    r = api.get("/api/screenshot", timeout=90)
    path = r.get("path") or next((s.get("path") for s in r.get("screenshots", [])), None)
    if path and not os.path.isabs(path): path = os.path.join(ROOT, path)
    shutil.copy(path, dst)
    return np.asarray(Image.open(dst).convert("RGB")).astype(np.float32)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag", default="w64_skin")
    ap.add_argument("--pose", default="190,48,668,90,-40")
    ap.add_argument("--settle", type=float, default=60.0)
    a = ap.parse_args()
    api = Api("http://127.0.0.1:8109"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception: pass
    x, y, z, yaw, pitch = (float(v) for v in a.pose.split(","))
    camera_set(api, {"x": x, "y": y, "z": z, "yaw": yaw, "pitch": pitch})
    time.sleep(a.settle)
    on = shot(api, EV / f"{a.tag}_on.png")
    print("skin off:", api.debug("water_av_skin", {"on": False}).get("on")); time.sleep(6)
    off = shot(api, EV / f"{a.tag}_off.png")
    api.debug("water_av_skin", {"on": True})
    h = on.shape[0]; bands = 24
    rows = []
    for b in range(bands):
        s0, s1 = b * h // bands, (b + 1) * h // bands
        mo, mf = on[s0:s1].mean(axis=(0, 1)), off[s0:s1].mean(axis=(0, 1))
        rows.append({"rows": [s0, s1], "on_rgb": [round(float(v), 1) for v in mo], "off_rgb": [round(float(v), 1) for v in mf],
                     "skin_px_changed_pct": round(float((np.abs(on[s0:s1] - off[s0:s1]).sum(axis=2) > 12).mean() * 100), 1)})
    out = {"pose": a.pose, "bands": rows}
    (EV / f"{a.tag}.json").write_text(json.dumps(out, indent=1))
    for r in rows: print(r)


if __name__ == "__main__":
    main()
