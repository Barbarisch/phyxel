"""58.18: where does a woken RiverCarve patch's water go as it sinks? The patch's drawn surface on a 1 m grid over its box at wake and
after it settles; the level rule on (shipped in this build) and off (the rule before, live switch), each from a fresh wake."""
import sys, time, json, statistics
import pathlib; sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import water_edge_blend_clips as ebc
from water_bench import Api, camera_set

api = Api("http://127.0.0.1:8113"); api.wait_status(600)
camera_set(api, {"x": -2219.0, "y": 93.0, "z": -1339.5, "yaw": 180.0, "pitch": -14.0})
t0 = time.time()
while time.time() - t0 < 300:
    d = api.debug("water_spans_stored", {"x1": -2260, "z1": -1370, "x2": -2190, "z2": -1310})
    if (d.get("spans") or 0) > 2000: break
    time.sleep(5)
time.sleep(5)
out = {}
for rule in (True, False):
    api.debug("water_av_record_draw", {"level_rule": rule})
    api.debug("water_av_record_draw", {"on": False}); time.sleep(1); api.debug("water_av_record_draw", {"on": True}); time.sleep(4)
    ebc.setup_patch(api)
    ps = [v for v in ebc.volumes(api) if v.get("is_patch")]
    if not ps: out[str(rule)] = "no patch"; continue
    b = ps[0]["box"]; (x0, _, z0), (x1, _, z1) = b["min"], b["max"]
    pts = [[x + 0.5, z + 0.5] for z in range(z0, z1 + 1) for x in range(x0, x1 + 1)]
    first = {(p[0], p[1]): r.get("drawn") for p, r in zip(pts, ebc.probe(api, pts))}
    m0 = ps[0].get("mass")
    time.sleep(30)
    ps = [v for v in ebc.volumes(api) if v.get("is_patch")]
    last = {(p[0], p[1]): r.get("drawn") for p, r in zip(pts, ebc.probe(api, pts))}
    m1 = ps[0].get("mass") if ps else None
    drops = sorted(((first[k] - last[k], k) for k in first if first[k] is not None and last[k] is not None), reverse=True)
    vals = [v for v in last.values() if v is not None]
    out[str(rule)] = {"box": b, "mass": [m0, m1], "median_first": statistics.median([v for v in first.values() if v is not None]),
                      "median_last": statistics.median(vals), "wet_first": sum(v is not None for v in first.values()),
                      "wet_last": len(vals), "biggest_drops": [(round(d, 3), k) for d, k in drops[:8]],
                      "dry_then_wet": [k for k in first if first[k] is None and last[k] is not None][:12],
                      "wet_then_dry": [k for k in first if first[k] is not None and last[k] is None][:12]}
    api.debug("clear_dynamics")
    for v in ebc.volumes(api): api.debug("water_av_sleep", {"id": v["id"], "force": True})
    time.sleep(3)
api.debug("water_av_record_draw", {"level_rule": True})
for k, v in out.items():
    if isinstance(v, str): print(k, v); continue
    print("level rule", k, "| mass", [round(m, 3) if m else m for m in v["mass"]], "| median", round(v["median_first"], 4), "->", round(v["median_last"], 4),
          "| wet", v["wet_first"], "->", v["wet_last"], "| biggest drops", v["biggest_drops"][:5], "| dry->wet", len(v["dry_then_wet"]), "wet->dry", len(v["wet_then_dry"]))
