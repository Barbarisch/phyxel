#!/usr/bin/env python3
"""Phase 2d.3 live check (docs/TreeSystemPlan.md §3.12): flora glow lights register per PLANT on Release.

Launches the FloraWaterLab project (port 8471) on a forge-v2 seed-7 Perlin world, finds an enchanted oak with the
engine's own flora plan (/api/debug/flora_plan, a grid search), poses the camera above it, waits for residency and
reads the light census (/api/debug/light_stats: registered lights by source). PREDICTION: by_source.flora > 0,
<= 4 per enchanted oak / 2 per glow bush in view, and emissive_voxel lights do not count the glowing bark (the per-block
scan skips floraGlow). A pool-v1 control at the same spot shows the old per-block emitters instead.
Provenance: every plant is the engine's forge-v2 generation; nothing is placed.
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flora_2c_rig_e as R  # noqa: E402


def find_enchanted():
    for r in range(0, 4096, 384):
        for (dx, dz) in ([(0, 0)] if r == 0 else [(r, 0), (-r, 0), (0, r), (0, -r), (r, r), (-r, -r), (r, -r), (-r, r)]):
            p = R.call("POST", "/api/debug/flora_plan", {"x": dx, "z": dz, "radius": 192}, timeout=300)
            hits = [t for t in p.get("trees", []) if t.get("species") == "enchanted_oak"]
            if hits:
                return hits[0], len(hits)
    return None, 0


def run(flora_on, spot, tag, log):
    R.write_game((spot[0], spot[1], spot[2]) if spot else (0.0, 60.0, 0.0), flora_on)
    proc = R.launch()
    try:
        if spot is None:
            t, n = find_enchanted()
            if not t:
                log.append(f"[{tag}] no enchanted oak found in the search")
                return None, None
            spot = (float(t["x"]), float(t["y"]), float(t["z"]))
            log.append(f"[{tag}] enchanted oak at {spot} ({n} in its 384 m window), found by flora_plan")
        pose = {"position": {"x": spot[0], "y": spot[1] + 30.0, "z": spot[2] + 30.0}, "yaw": -90.0, "pitch": -40.0}
        R.call("POST", "/api/camera", pose)
        time.sleep(60.0)
        R.call("POST", "/api/camera", pose)
        time.sleep(15.0)
        ls = R.call("GET", "/api/debug/light_stats", timeout=60)
        plan = R.call("POST", "/api/debug/flora_plan", {"x": spot[0], "z": spot[2], "radius": 64}, timeout=300)
        by = {}
        for t in plan.get("trees", []):
            by[t.get("species")] = by.get(t.get("species"), 0) + 1
        log.append(f"[{tag}] pose {pose}; light_stats by_source {json.dumps(ls.get('by_source', ls))[:600]}")
        log.append(f"[{tag}] glowing plants planned within 64 m: enchanted_oak {by.get('enchanted_oak', 0)}, "
                   f"glow_bush {by.get('glow_bush', 0)}")
        shot = R.call("GET", "/api/screenshot", timeout=60)
        log.append(f"[{tag}] screenshot {shot.get('path')}")
        return spot, ls
    finally:
        R.stop(proc)


def main():
    log = []
    spot, new = run(True, None, "forge-v2", log)
    if spot is None:
        print("\n".join(log)); return 1
    _, ctl = run(False, spot, "pool-v1 control", log)
    nb = (new or {}).get("by_source", {})
    ok = nb.get("flora", 0) > 0
    log.append("RESULT: " + ("PASS" if ok else "FAIL") + f" (forge-v2 flora lights {nb.get('flora', 0)}, "
               f"emissive_voxel {nb.get('emissive_voxel', 0)}; control emissive_voxel "
               f"{(ctl or {}).get('by_source', {}).get('emissive_voxel', 0)})")
    print("\n".join(log))
    with open(os.path.join(R.REPO, "docs", "evidence", "flora", "p2d_glow_live.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(log) + "\n")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
