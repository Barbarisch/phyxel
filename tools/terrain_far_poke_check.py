import sys, os, time, json
sys.path.insert(0, "G:/Github/phyxel/tools")
from water_bench import Api, camera_set
from PIL import Image
import numpy as np
ROOT = "G:/Github/phyxel"; OUT = "C:/Users/jack/AppData/Local/Temp/claude/29dc80514f5e1abd/175e6063-a347-4044-9a8f-cd2455477f82/scratchpad/cracks/"
api = Api("http://127.0.0.1:8109")
def shot(name):
    time.sleep(6)
    r = api.get("/api/screenshot", timeout=90)
    p = r.get("path") or next((s.get("path") for s in r.get("screenshots", [])), None)
    if p and not os.path.isabs(p): p = os.path.join(ROOT, p)
    im = Image.open(p).crop((242, 43, 1197, 672)); im.save(OUT + name + ".png")
    a = np.asarray(im.convert("RGB")).astype(int)[200:500]   # the near terrain band
    beige = int(((np.abs(a[..., 0] - a[..., 2]) > 8) & (a.sum(axis=2) < 700)).sum())   # tinted (not the flat white) pixels
    print(name, "tinted px in the near band:", beige)
camera_set(api, {"x": 197.0, "y": 24.0, "z": 686.0, "yaw": 90.0, "pitch": -25.0})
shot("far_on")
print(json.dumps(api.post("/api/debug/far_terrain", {"enabled": False}))[:200])
shot("far_off")
api.post("/api/debug/far_terrain", {"enabled": True})
shot("far_on_again")
