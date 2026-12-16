#!/usr/bin/env python3
"""Phase 2d live check (docs/TreeSystemPlan.md §3.6): forge-v2 far trees draw their per-(species, bucket) meshes on Release.

Launches build/editor/Release/phyxel.exe on the FloraWaterLab project (port 8471) with a forge-v2 seed-7 Perlin world,
poses the camera at a STATED pose above forest looking out, waits, then records: the engine log's bucket-mesh build
lines ("Flora '<species>' bucket <b> far meshes built"), /api/debug/lod_report, and a screenshot path. Provenance: every
tree is the engine's own forge-v2 generation; nothing is placed. A control run (pool-v1, same pose) shows template
meshes only (no bucket lines).
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flora_2c_rig_e as R  # noqa: E402  (launch / stop / write_game / call)

POSE = {"position": {"x": 300.0, "y": 150.0, "z": 120.0}, "yaw": 0.0, "pitch": -12.0}


def run(flora_on, tag, log):
    R.write_game((300.0, 110.0, 80.0), flora_on)
    g = json.load(open(os.path.join(R.PROJ, "game.json"), encoding="utf-8"))
    g["world"]["loadRadius"] = 3
    g["world"]["unloadRadius"] = 5
    g["camera"] = {"position": POSE["position"], "yaw": POSE["yaw"], "pitch": POSE["pitch"]}
    json.dump(g, open(os.path.join(R.PROJ, "game.json"), "w", encoding="utf-8"), indent=1)
    logp = os.path.join(R.REPO, "phyxel.log")
    start = os.path.getsize(logp) if os.path.exists(logp) else 0
    proc = R.launch()
    try:
        R.call("POST", "/api/camera", POSE)
        time.sleep(90.0)
        R.call("POST", "/api/camera", POSE)
        time.sleep(10.0)
        lod = R.call("GET", "/api/debug/lod_report", timeout=60)
        shot = R.call("GET", "/api/screenshot", timeout=60)
        txt = open(logp, encoding="utf-8", errors="replace").read()[start:] if os.path.exists(logp) else ""
        built = [ln.strip() for ln in txt.splitlines() if "far meshes built" in ln or "stay cards" in ln]
        log.append(f"[{tag}] pose {POSE}; bucket-mesh log lines {len(built)}: {built[:12]}")
        trees = {k: v for k, v in lod.items() if "tree" in k.lower()}
        log.append(f"[{tag}] lod_report tree fields: {json.dumps(trees)[:1500]}")
        log.append(f"[{tag}] screenshot: {json.dumps(shot)[:300]}")
        errs = [ln.strip() for ln in txt.splitlines() if "[ERROR]" in ln or "VUID" in ln][:5]
        log.append(f"[{tag}] errors in log: {errs}")
        return built
    finally:
        R.stop(proc)


def main():
    log = []
    ctl = run(False, "pool-v1 control", log)
    new = run(True, "forge-v2", log)
    ok = any("bucket" in b for b in new) and not any("bucket" in b for b in ctl)
    log.append("RESULT: " + ("PASS" if ok else "FAIL") + " (forge-v2 builds bucket meshes; the pool-v1 control builds none)")
    print("\n".join(log))
    with open(os.path.join(R.REPO, "docs", "evidence", "flora", "p2d_far_live.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(log) + "\n")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
