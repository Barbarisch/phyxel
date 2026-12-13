"""58.17 red: does the shore band's RELEASE leave the record above the still sea level? Fresh Coast, shore follow OFF: read the record
along a line through the beach (control); follow ON with the viewer there (the band forms), wait, move the viewer 30 m east (the band
releases), read the same line again. Prints both and the release stats."""
import sys, time, json
import pathlib; sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import water_edge_blend_clips as ebc
from water_bench import Api, camera_set
api = Api("http://127.0.0.1:8109"); api.wait_status(900)
X = float(sys.argv[1]) if len(sys.argv) > 1 else 130.5
zs = [690.5 + k for k in range(16)]
pts = [[X + dx, z] for dx in (0.0, 4.0, 8.0) for z in zs]
def rec():
    return [(r.get("record"), r.get("volume_id")) for r in ebc.probe(api, pts)]
print("follow off:", api.post("/api/debug/water_av_shore_follow", {"on": False}).get("on"))
api.debug("water_av_realtime", {"on": True})
api.debug("water_locality", {"test_viewer": [X, 18.5, 690.0]})
camera_set(api, {"x": X, "y": 19.0, "z": 688.0, "yaw": 90.0, "pitch": -30.0}); time.sleep(8)
before = rec()
api.post("/api/debug/water_av_shore_follow", {"on": True})
t0 = time.time()
while time.time() - t0 < 30 and not api.post("/api/debug/water_av_shore_follow", {}).get("band_id"): time.sleep(0.5)
st1 = api.post("/api/debug/water_av_shore_follow", {}); time.sleep(12)
api.debug("water_locality", {"test_viewer": [X + 40.0, 18.5, 690.0]}); time.sleep(10)
st2 = api.post("/api/debug/water_av_shore_follow", {})
after = rec()
api.post("/api/debug/water_av_shore_follow", {"on": False}); api.debug("water_locality", {"clear_test_viewer": True})
print("band at first:", st1.get("min"), st1.get("max"), "| after the move:", st2.get("min"), st2.get("max"), "releases", st2.get("releases"),
      "returned", st2.get("returned_m3"), "residue", st2.get("residue_m3"), "release_ms", st2.get("release_ms"))
above_b = above_a = 0
for p, b, a in zip(pts, before, after):
    fb = "-" if b[0] is None else f"{(b[0] - 16.0) * 1000:7.1f}"
    fa = "-" if a[0] is None else f"{(a[0] - 16.0) * 1000:7.1f}"
    if b[0] is not None and b[0] > 16.0 + 1e-3: above_b += 1
    if a[0] is not None and a[0] > 16.0 + 1e-3: above_a += 1
    print(p, "record - still (mm): before", fb, "| after the band left", fa, "(vol", a[1], ")")
print(json.dumps({"columns_above_still_before": above_b, "after": above_a, "of": len(pts)}))
