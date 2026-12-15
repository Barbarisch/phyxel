#!/usr/bin/env python3
"""Phase-1b owner-stop rig (docs/TreeSystemPlan.md §6 1b): the age-aware model beside today's forge, in the engine.

Provenance: every model plant is phyxel_floraforge --species ... (core/voxfound/FloraModel) output written to
resources/templates_g8/flora_preview/fp_*.voxel by tools/flora_1b_previews.py; every forge plant is the COMMITTED
resources/templates_g8/nature/forge_*.voxel. Both are stamped with the engine's own spawn_template (no hand-placed
voxels). Engine: build/editor/Release/phyxel.exe --project <FloraLab> --port 8471 (flat world, no planned flora).

Modes:
  pairs   : forge template (left) vs model plant (right) per species, one stated pose per pair:
            camera at (pair centre x, ground + 0.5 H, pair z + 2 H + 10), yaw -90 (looking -z), pitch -5.
  row NAME: a row of templates (e.g. the oak age series or decay stages) at one pose.
  leaves  : 16 copies of the 1-cell-leaf oak OR the 2-cell-leaf oak (--leafres), measured faces + FPS at one pose.
"""
import argparse
import json
import math
import os
import sys
import time
import urllib.request

API = "http://127.0.0.1:8471"
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
G8 = os.path.join(REPO, "resources", "templates_g8")
GROUND = 16.0


def call(method, path, body=None, timeout=60):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(API + path, data=data, method=method, headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read().decode() or "{}")


def bounds(name):
    for d, _, fs in os.walk(G8):
        if name + ".voxel" in fs:
            xs = ys = zs = 0
            for ln in open(os.path.join(d, name + ".voxel"), encoding="utf-8"):
                t = ln.split()
                if not t or t[0] not in ("B", "V"):
                    continue
                x, y, z = int(t[1]), int(t[2]), int(t[3])
                sx, sy, sz = (int(t[4]), int(t[5]), int(t[6])) if t[0] == "B" else (1, 1, 1)
                xs, ys, zs = max(xs, x + sx), max(ys, y + sy), max(zs, z + sz)
            return xs / 8.0, ys / 8.0, zs / 8.0
    raise FileNotFoundError(name)


def spawn_centered(name, cx, cz):
    bx, by, bz = bounds(name)
    # snap off: placed exactly on the flat ground (y = 16 m), never onto stray geometry
    r = call("POST", "/api/world/template", {"name": name, "position": {"x": cx - bx / 2, "y": GROUND, "z": cz - bz / 2},
                                              "static": True, "snap": False}, timeout=120)
    if not r.get("success"):
        raise RuntimeError(f"{name}: {r}")
    return by, r


def settle(seconds=4.0):
    time.sleep(seconds)


def shot(label, pose, out):
    call("POST", "/api/camera", pose)
    settle()
    s = call("GET", "/api/screenshot", timeout=30)
    stats = call("GET", "/api/render/stats")
    timing = call("GET", "/api/debug/engine_timing")
    out.append({"label": label, "pose": pose, "screenshot": s, "render_stats": stats, "timing": timing})
    print(label, s.get("path"), flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mode")
    ap.add_argument("names", nargs="*")
    ap.add_argument("--leafres", type=int, default=2)
    ap.add_argument("--template", default="", help="leaves mode: stamp this template instead of fp_oak_leafN")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    out = []
    if a.mode == "pairs":
        # every pair at the SAME place near the origin (the editable region is bounded), one pair at a time:
        # spawn forge (left) + model (right), shoot, undo both
        pairs = json.load(open(os.path.join(REPO, "docs", "evidence", "flora", "p1b_preview_set.json")))["pairs"]
        cx, cz = 0.0, 0.0
        for p in pairs:
            bxf, _, _ = bounds(p["template"])
            bxm, _, _ = bounds("fp_" + p["species"])
            d = 0.5 * max(bxf, bxm) + 1.0
            hf, rf = spawn_centered(p["template"], cx - d, cz)
            hm, rm = spawn_centered("fp_" + p["species"], cx + d, cz)
            p["spawn"] = {"forge_cells": rf["cells"], "forge_clipped": rf.get("clipped_outside_region"),
                          "model_cells": rm["cells"], "model_clipped": rm.get("clipped_outside_region"), "half_gap": d}
            H = max(p["template_H"], 4.0)
            pose = {"position": {"x": cx, "y": GROUND + 0.5 * H, "z": cz + 2.0 * H + 10.0}, "yaw": -90.0, "pitch": -5.0}
            shot(f"pair {p['species']} vs {p['template']}", pose, out)
            out[-1]["pair"] = p
            u1 = call("POST", "/api/undo", {}, timeout=120)
            u2 = call("POST", "/api/undo", {}, timeout=120)
            out[-1]["undo"] = [{k: u.get(k) for k in ("success", "operation", "error")} for u in (u1, u2)]
    elif a.mode == "row":
        # a series (e.g. oak decay stages) at ONE place and ONE pose, sized to the tallest member: spawn, shoot, undo
        H = max(bounds(n)[1] for n in a.names)
        W = max(max(bounds(n)[0], bounds(n)[2]) for n in a.names)
        pose = {"position": {"x": 0.0, "y": GROUND + 0.5 * H, "z": max(1.4 * H, 1.2 * W) + 6.0}, "yaw": -90.0,
                "pitch": -5.0}
        call("POST", "/api/camera", pose)
        settle(10)                      # let the streamed region recentre on the camera BEFORE stamping
        for n in a.names:
            h, r = spawn_centered(n, 0.0, 0.0)
            shot("row " + n, pose, out)
            u = call("POST", "/api/undo", {}, timeout=120)
            out[-1].update({"spawned": n, "cells": r["cells"], "clipped": r.get("clipped_outside_region"),
                            "undo": {k: u.get(k) for k in ("success", "operation", "error")}})
    elif a.mode == "leaves":
        # 16 copies (--leafres 1 | 2), or the control (--leafres 0: nothing spawned), at one pose; 30 s settle so the
        # edited chunks finish re-meshing / LOD refresh before sampling; 20 samples of faces + frame time
        if a.leafres > 0 or a.template:
            name = a.template or f"fp_oak_leaf{a.leafres}"
            for i in range(16):
                spawn_centered(name, (i % 4) * 14.0 - 21.0, -(i // 4) * 14.0)
        pose = {"position": {"x": 0.0, "y": GROUND + 12.0, "z": 40.0}, "yaw": -90.0, "pitch": -12.0}
        call("POST", "/api/camera", pose)
        settle(30)
        samples = []
        for k in range(20):
            samples.append({"vf": call("POST", "/api/debug/voxfound_preview", {"stats": True}),
                            "timing": call("GET", "/api/debug/engine_timing")})
            time.sleep(0.5)
        gpu = call("GET", "/api/debug/gpu_scopes")
        s = call("GET", "/api/screenshot", timeout=30)
        out.append({"label": ("16 x " + a.template) if a.template else
                    (f"16 oaks, {a.leafres}-cell leaves" if a.leafres else "control: no oaks"),
                    "pose": pose, "screenshot": s, "samples": samples, "gpu_scopes": gpu})
        print(s.get("path"))
    json.dump(out, open(a.out, "w"), indent=1)


if __name__ == "__main__":
    sys.exit(main())
